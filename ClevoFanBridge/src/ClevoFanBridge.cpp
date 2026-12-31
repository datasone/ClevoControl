/*
 * ClevoFanBridge.kext - Clevo WMBB bridge for macOS (G150T / N15XSD and similar)
 *
 * Based on datasone/ClevoControl (MIT License, 2017).
 *
 * Design notes (kernel-safety audit):
 *   - No global IOLock or global IOACPIPlatformDevice pointer. All state is
 *     per-instance; the kern_ctl unitinfo points to the active instance.
 *   - ctl_flags = CTL_FLAG_PRIVILEGED only. ctl_id=0 is dynamically assigned,
 *     so CTL_FLAG_REG_ID_UNIT must NOT be set (per sys/kern_control.h).
 *   - ctl_enqueuedata() is always called AFTER releasing ioLock, and never
 *     while holding any lock, to respect kernel lock ordering.
 *   - ctl_deregister() is called in stop() without holding ioLock, avoiding
 *     deadlock with in-flight ctl_send_func callbacks.
 *   - Every OSObject returned by evaluateObject() is released on all paths.
 *   - _kmod_info uses KMOD_EXPLICIT_DECL with info_version = 1.
 *
 * Wire protocol (user -> kernel), struct FanBridgeRequest (12 bytes):
 *   uint32_t arg0, arg1, arg2   ->  \_SB.WMI.WMBB via SMCD.WMIB
 *
 * Kernel -> user reply, struct FanBridgeReply (268 bytes):
 *   uint32_t status (0 = ok)
 *   uint32_t type   (0 = none, 1 = integer, 2 = buffer, 3 = package)
 *   uint32_t count  (elements or bytes)
 *   uint8_t  data[256]
 */

#include <IOKit/IOService.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <mach/kmod.h>
#include <sys/kern_control.h>
#include <sys/errno.h>
#include <libkern/libkern.h>
#include "ClevoFanBridge.hpp"

OSDefineMetaClassAndStructors(local_g150t_ClevoFanBridge, IOService)

#define kClevoControlCtlName "moe.datasone.clevocontrol.ctl"
#define kReplyMaxData 256

struct FanBridgeRequest {
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
};

struct FanBridgeReply {
    uint32_t status;
    uint32_t type;
    uint32_t count;
    uint8_t  data[kReplyMaxData];
};

// Only published after ctl_register() succeeds; cleared before ctl_deregister().
static ClevoFanBridge *gActiveBridge = nullptr;

bool ClevoFanBridge::init(OSDictionary *dict)
{
    if (!IOService::init(dict))
        return false;
    ioLock = IOLockAlloc();
    device = nullptr;
    ctlRef = nullptr;
    registered = false;
    return ioLock != nullptr;
}

void ClevoFanBridge::free()
{
    if (ioLock) {
        IOLockFree(ioLock);
        ioLock = nullptr;
    }
    IOService::free();
}

errno_t ClevoFanBridge::handleSet(kern_ctl_ref ctlref, unsigned int unit,
                                  void *unitinfo, int opt, void *data, size_t len)
{
    (void)ctlref; (void)unit; (void)unitinfo; (void)opt; (void)data; (void)len;
    return ENOTSUP;
}

errno_t ClevoFanBridge::handleGet(kern_ctl_ref ctlref, unsigned int unit,
                                  void *unitinfo, int opt, void *data, size_t *len)
{
    (void)ctlref; (void)unit; (void)unitinfo; (void)opt; (void)data;
    if (len) *len = 0;
    return ENOTSUP;
}

errno_t ClevoFanBridge::handleConnect(kern_ctl_ref ctlref, struct sockaddr_ctl *sac,
                                      void **unitinfo)
{
    (void)ctlref; (void)sac;
    if (!unitinfo)
        return EINVAL;
    ClevoFanBridge *inst = __atomic_load_n(&gActiveBridge, __ATOMIC_ACQUIRE);
    if (!inst || !inst->isReady())
        return ENOTCONN;
    *unitinfo = inst;
    return 0;
}

errno_t ClevoFanBridge::handleDisconnect(kern_ctl_ref ctlref, unsigned int unit,
                                         void *unitinfo)
{
    (void)ctlref; (void)unit; (void)unitinfo;
    return 0;
}

static void storeU64(uint8_t *dst, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        dst[i] = (uint8_t)((v >> (8 * i)) & 0xFF);
}

static void parseResult(OSObject *result, FanBridgeReply *reply)
{
    if (OSNumber *num = OSDynamicCast(OSNumber, result)) {
        reply->type = 1;
        reply->count = 1;
        storeU64(reply->data, num->unsigned64BitValue());
    } else if (OSData *dat = OSDynamicCast(OSData, result)) {
        reply->type = 2;
        reply->count = (uint32_t)min(dat->getLength(), (UInt32)kReplyMaxData);
        if (reply->count)
            bcopy(dat->getBytesNoCopy(), reply->data, reply->count);
    } else if (OSArray *arr = OSDynamicCast(OSArray, result)) {
        reply->type = 3;
        UInt32 n = arr->getCount();
        UInt32 out = 0;
        for (UInt32 i = 0; i < n; i++) {
            OSObject *obj = arr->getObject(i);
            if (OSNumber *num = OSDynamicCast(OSNumber, obj)) {
                if (out + 8 > kReplyMaxData)
                    break;
                storeU64(reply->data + out, num->unsigned64BitValue());
                out += 8;
            } else if (OSData *dat = OSDynamicCast(OSData, obj)) {
                UInt32 avail = (UInt32)(kReplyMaxData - out);
                UInt32 len = (UInt32)min(dat->getLength(), avail);
                if (len) {
                    bcopy(dat->getBytesNoCopy(), reply->data + out, len);
                    out += len;
                }
            }
        }
        reply->count = out;
    }
}

errno_t ClevoFanBridge::handleWrite(kern_ctl_ref ctlref, unsigned int unit,
                                    void *unitinfo, mbuf_t m, int flags)
{
    (void)flags;
    FanBridgeReply reply;
    bzero(&reply, sizeof(reply));

    ClevoFanBridge *self = static_cast<ClevoFanBridge *>(unitinfo);
    if (!self || !self->isReady()) {
        reply.status = ENOTCONN;
        ctl_enqueuedata(ctlref, unit, &reply, sizeof(reply), 0);
        return 0;
    }

    if (mbuf_len(m) < sizeof(FanBridgeRequest)) {
        reply.status = EINVAL;
        ctl_enqueuedata(ctlref, unit, &reply, sizeof(reply), 0);
        return 0;
    }

    FanBridgeRequest req;
    bzero(&req, sizeof(req));
    if (mbuf_copydata(m, 0, sizeof(req), &req) != 0) {
        reply.status = EINVAL;
        ctl_enqueuedata(ctlref, unit, &reply, sizeof(reply), 0);
        return 0;
    }

    // Echo self-test: never touches ACPI/EC. Verifies kern_ctl transport, lock,
    // memory copy and ctl_enqueuedata round-trip before any WMBB call is attempted.
    if (req.arg1 == 0xDEADBEEFu) {
        reply.type = 1;
        reply.count = 1;
        storeU64(reply.data, (uint64_t)(uint32_t)(req.arg2 ^ 0xFFFFFFFFu));
        ctl_enqueuedata(ctlref, unit, &reply, sizeof(reply), 0);
        return 0;
    }

    // Serialize ACPI evaluation on this instance. ctl_enqueuedata() is called
    // only after ioLock is released (kernel lock ordering: socket before ctl_mtx).
    IOLockLock(self->ioLock);
    IOACPIPlatformDevice *dev = self->device;
    if (dev) {
        OSObject *params[3];
        params[0] = OSNumber::withNumber((uint64_t)req.arg0, 32);
        params[1] = OSNumber::withNumber((uint64_t)req.arg1, 32);
        params[2] = OSNumber::withNumber((uint64_t)req.arg2, 32);

        OSObject *result = nullptr;
        if (params[0] && params[1] && params[2]) {
            if (dev->evaluateObject("WMIB", &result, params, 3) != kIOReturnSuccess)
                reply.status = EIO;
        } else {
            reply.status = ENOMEM;
        }

        if (params[0]) params[0]->release();
        if (params[1]) params[1]->release();
        if (params[2]) params[2]->release();

        if (result) {
            if (reply.status == 0)
                parseResult(result, &reply);
            result->release();
        }
    } else {
        reply.status = ENOTCONN;
    }
    IOLockUnlock(self->ioLock);

    ctl_enqueuedata(ctlref, unit, &reply, sizeof(reply), 0);
    return 0;
}

bool ClevoFanBridge::start(IOService *provider)
{
    IOACPIPlatformDevice *dev = OSDynamicCast(IOACPIPlatformDevice, provider);
    if (!dev || !ioLock)
        return false;

    // Only attach to our injected SMCD device. On macOS 15, _CID ("MON00000")
    // is exposed as the "compatible" property, while IONameMatch matches _HID
    // ("PNP0C02"). Verify "compatible" before claiming the device.
    OSObject *compatObj = dev->getProperty("compatible");
    bool isMon = false;
    if (OSData *dat = OSDynamicCast(OSData, compatObj)) {
        if ((dat->getLength() >= 8 && bcmp(dat->getBytesNoCopy(), "MON00000", 8) == 0) ||
            (dat->getLength() >= 7 && bcmp(dat->getBytesNoCopy(), "MON0000", 7) == 0))
            isMon = true;
    } else if (OSString *str = OSDynamicCast(OSString, compatObj)) {
        if (str->isEqualTo("MON00000") || str->isEqualTo("MON0000"))
            isMon = true;
    }
    if (!isMon)
        return false;

    if (!IOService::start(provider))
        return false;

    dev->retain();
    device = dev;

    struct kern_ctl_reg ep_ctl;
    bzero(&ep_ctl, sizeof(ep_ctl));
    ep_ctl.ctl_id = 0;              // dynamically assigned
    ep_ctl.ctl_unit = 0;
    strlcpy(ep_ctl.ctl_name, kClevoControlCtlName, sizeof(ep_ctl.ctl_name));
    // CTL_FLAG_REG_ID_UNIT is forbidden with a dynamic ctl_id.
    ep_ctl.ctl_flags = CTL_FLAG_PRIVILEGED;
    ep_ctl.ctl_send = handleWrite;
    ep_ctl.ctl_setopt = handleSet;
    ep_ctl.ctl_getopt = handleGet;
    ep_ctl.ctl_connect = handleConnect;
    ep_ctl.ctl_disconnect = handleDisconnect;

    kern_ctl_ref ref = nullptr;
    errno_t err = ctl_register(&ep_ctl, &ref);
    if (err != 0) {
        IOLog("ClevoFanBridge: ctl_register failed (%d)\n", err);
        device->release();
        device = nullptr;
        IOService::stop(provider);
        return false;
    }

    ctlRef = ref;
    registered = true;
    __atomic_store_n(&gActiveBridge, this, __ATOMIC_RELEASE);

    IOLog("ClevoFanBridge: ready, WMBB bridge registered\n");
    return true;
}

void ClevoFanBridge::stop(IOService *provider)
{
    ClevoFanBridge *expected = this;
    __atomic_compare_exchange_n(&gActiveBridge, &expected, nullptr, false,
                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);

    // Do NOT hold ioLock here: ctl_deregister() waits for in-flight callbacks.
    if (registered && ctlRef) {
        ctl_deregister(ctlRef);
        ctlRef = nullptr;
        registered = false;
    }

    if (device) {
        device->release();
        device = nullptr;
    }
    IOService::stop(provider);
}

// Kernel collection loader validates _kmod_info->info_version == KMOD_INFO_VERSION (1).
extern "C" {
static kern_return_t clevo_module_start(struct kmod_info *, void *) { return KERN_SUCCESS; }
static kern_return_t clevo_module_stop(struct kmod_info *, void *)  { return KERN_SUCCESS; }
KMOD_EXPLICIT_DECL(local_g150t_ClevoFanBridge, "1.0.0", clevo_module_start, clevo_module_stop)
}
