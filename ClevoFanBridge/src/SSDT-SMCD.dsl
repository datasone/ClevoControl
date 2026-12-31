/*
 * SSDT-SMCD.dsl  -  Clevo WMBB bridge for Thunderobot G150T / Clevo N15XSD
 *
 * Exposes \_SB.WMI.WMBB(Arg0, Arg1, Arg2) through a MON00000 device
 * named SMCD, which ClevoFanBridge.kext (and datasone/ClevoControl.kext) matches.
 *
 * Calling WMBB directly from a kernel driver causes a kernel panic on Clevo
 * firmware; routing through SMCD.WMIB is the established safe workaround.
 *
 * Compile:  iasl -tc -p build/SSDT-SMCD src/SSDT-SMCD.dsl
 */
DefinitionBlock ("", "SSDT", 2, "G150T", "SMCD", 0x00000001)
{
    External (\_SB.WMI.WMBB, MethodObj)    // 3 arguments

    Device (SMCD)
    {
        Name (_HID, EisaId ("PNP0C02"))    // _HID: PNP0C02
        Name (_CID, "MON00000")            // _CID: MON00000

        Method (WMIB, 3, Serialized)
        {
            Return (\_SB.WMI.WMBB (Arg0, Arg1, Arg2))
        }
    }
}
