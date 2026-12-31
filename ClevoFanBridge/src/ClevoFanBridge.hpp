#ifndef ClevoFanBridge_hpp
#define ClevoFanBridge_hpp

#include <IOKit/IOService.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>

#define ClevoFanBridge local_g150t_ClevoFanBridge

class ClevoFanBridge : public IOService
{
    OSDeclareDefaultStructors(local_g150t_ClevoFanBridge)

public:
    virtual bool init(OSDictionary *dict = nullptr) override;
    virtual void free() override;
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;

    bool isReady() const { return ioLock != nullptr && device != nullptr; }

    static errno_t handleSet(kern_ctl_ref ctlref, unsigned int unit,
                             void *unitinfo, int opt, void *data, size_t len);
    static errno_t handleGet(kern_ctl_ref ctlref, unsigned int unit,
                             void *unitinfo, int opt, void *data, size_t *len);
    static errno_t handleConnect(kern_ctl_ref ctlref, struct sockaddr_ctl *sac,
                                 void **unitinfo);
    static errno_t handleDisconnect(kern_ctl_ref ctlref, unsigned int unit,
                                    void *unitinfo);
    static errno_t handleWrite(kern_ctl_ref ctlref, unsigned int unit,
                               void *unitinfo, mbuf_t m, int flags);

private:
    IOLock *ioLock;                     // per-instance lock, never global
    IOACPIPlatformDevice *device;       // retained in start(), released in stop()
    kern_ctl_ref ctlRef;
    bool registered;
};

#endif
