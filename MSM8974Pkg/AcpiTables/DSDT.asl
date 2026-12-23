/*
 * DSDT for the Sony Xperia Z2 (D6503, MSM8974AB).
 *
 * This is the platform namespace an ACPI OS gets. It describes the hardware
 * this firmware actually drives, with addresses and GSI numbers taken from
 * Include/Platform/iomap.h and Include/Platform/irqs.h - the same values the
 * firmware's own drivers use.
 *
 * The device identifiers and property packages are not invented: they are the
 * ones the Windows-10-ARM32 build for the Lumia 930 (RM-1087 "Martini", same
 * MSM8974 family) binds its Qualcomm drivers with. They were read out of that
 * phone's own ACPI tables, which its UEFI loads from the "PLAT" partition:
 *
 *     PLAT (FAT, LBA 167936..184319)
 *         DSDT @0x0000A000  132544 bytes  OEM "QCOMM", OEM table "MSM8960"
 *         SSDT @0x00002D00     2779 bytes  OEM "NOKIA"
 *
 *     python3 scripts/extract_ffu.py --extract-partition PLAT \
 *         --output PLAT.img <lumia-930.ffu>
 *
 * docs/LUMIA-ACPI.md has the HID table this file is based on.
 *
 * Two facts from those tables shape what follows:
 *   - a device gets its register bases from a "PROP" package (DalDeviceId,
 *     ClkrgmBase, TlmmBase, ...) instead of from a separate clock-controller
 *     device, so this DSDT has no GCC node;
 *   - an SDCC controller is described by the SDHCI register window (base +
 *     0x900) plus one child device per slot whose _ADR is the slot number.
 *
 * Interrupt numbers are GSIs, i.e. SPI number + 32.
 */

DefinitionBlock ("DSDT.aml", "DSDT", 5, "QCOM  ", "SIRIUS  ", 0x00000001)
{
    Scope (\_SB)
    {
        /*
         * The debug UART: BLSP1 UART2 at 0xF991E000 on GPIO4/5, which DBG2
         * names as \_SB.UAR2. This is the console the firmware prints through.
         * The name, the HID, the GSI and the PROP package all match the Lumia
         * 930's \_SB.UAR2, so the same Windows driver (QCOM2424) binds here.
         */
        Device (UAR2)
        {
            Name (_HID, "QCOM2424")
            Name (_UID, 0x02)
            Name (_CCA, 0)                                  // not cache coherent
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xF991E000, 0x00000100)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 140 }
                    GpioInt (Edge, ActiveLow, Exclusive, PullDown, 0x0000,
                        "\\_SB.GIO0", 0x00, ResourceConsumer, ,)
                        { 5 }
                })
                Return (RBUF)
            }

            /*
             * Register bases the driver needs but that _CRS does not carry:
             * the QGIC, the clock controller and TLMM, plus the two UART pins.
             */
            Method (PROP, 0, NotSerialized)
            {
                Name (RBUF, Package (0x0E)
                {
                    "DalDeviceId", 0x02001001,
                    "EnableDma",   Zero,
                    "QgicBase",    0xF9000000,
                    "ClkrgmBase",  0xFC400000,
                    "TlmmBase",    0xFD510000,
                    "GpioRxData",  0x05,
                    "GpioTxData",  0x04
                })
                Return (RBUF)
            }
        }

        /*
         * eMMC (SDCC1): the SDHCI "host" window at 0xF9824900, GSI 155
         * (SPI 123) and an EMMC child whose _ADR is the slot number.
         */
        Device (SDC1)
        {
            Name (_HID, "QCOM2466")
            Name (_CID, "ACPIQCOM2466")
            Name (_UID, Zero)
            Name (_CCA, 0)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xF9824900, 0x00000200)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 155 }
                })
                Return (RBUF)
            }

            Device (EMMC)
            {
                Method (_ADR, 0, NotSerialized) { Return (0x08) }
                Method (_RMV, 0, NotSerialized) { Return (Zero) }
            }
        }

        /*
         * microSD (SDCC2) - the TF card the firmware autoboots from. Same
         * controller type, so the same HID, a different _UID; its child slot is
         * numbered 9 by the same convention the eMMC slot follows (8), which is
         * unverified until the driver actually binds.
         */
        Device (SDC2)
        {
            Name (_HID, "QCOM2466")
            Name (_CID, "ACPIQCOM2466")
            Name (_UID, One)
            Name (_CCA, 0)
            /* Not present: the microSD/TF slot is dead on the target device and
               the SDCC2 controller asserts its interrupt line forever, which
               storms IRQ 253 (GSI 253) once a driver connects it. */
            Method (_STA, 0, NotSerialized) { Return (Zero) }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xF98A4900, 0x00000200)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 253 }
                })
                Return (RBUF)
            }

            Device (SD)
            {
                Method (_ADR, 0, NotSerialized) { Return (0x09) }
                Method (_RMV, 0, NotSerialized) { Return (Zero) }
            }
        }

        /*
         * TLMM, the SoC's GPIO controller. Like the Lumia's \_SB.GIO0 it also
         * publishes OFNI, a two byte configuration the Windows GPIO driver
         * reads before it programs the block.
         */
        Device (GIO0)
        {
            Name (_HID, "QCOM2405")
            Name (_UID, Zero)
            Name (_CCA, 0)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xFD510000, 0x00002000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 240 }
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 240 }
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 240 }
                })
                Return (RBUF)
            }

            Method (OFNI, 0, NotSerialized)
            {
                Name (RBUF, Buffer (0x02) { 0x92, 0x00 })
                Return (RBUF)
            }
        }

        /*
         * DWC3 USB controller (Synopsys): 0xF9200000, IRQs 163 (core) and
         * 211 (OTG). This is the same ACPI description as the Lumia 930's
         * \_SB.UFN0 (QCOM2484, UFX Synopsys function controller driver).
         */
        Device (UFN0)
        {
            Name (_HID, "QCOM2484")
            Name (_UID, Zero)
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xF9200000, 0x00100000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 163 }
                    Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake) { 211 }
                })
                Return (RBUF)
            }

            Method (_HSP, 0, NotSerialized)
            {
                Return (One)
            }
        }

        /*
         * SPMI, the bus the PMICs are reached through. The Lumia declares no
         * interrupt for it - the PMIC interrupts arrive as GPIO interrupts from
         * the PMIC's own child devices - so this matches that.
         */
        Device (SPMI)
        {
            Name (_HID, "QCOM2404")
            Name (_UID, One)
            Name (_CCA, 0)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xFC4C0000, 0x00100000)
                })
                Return (RBUF)
            }
        }

        /*
         * The four Krait cores. Windows expects a processor device per core;
         * the MADT describes the GIC side of them.
         */
        Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, Zero) }
        Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, One) }
        Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 0x02) }
        Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 0x03) }
    }
}
