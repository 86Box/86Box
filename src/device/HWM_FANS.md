# Guest fan controls

The boards in this tree use separate hardware monitors for fan control. The emulation thread supplies CPU temperature and live tachometer speeds through `hwm_fan_update`. A returned mask bit means that the guest has programmed a connected output. A duty of 0 or 255 is an explicit request. An untouched controller leaves speed selection to the host fan settings. Clearing the input mask restores the original board readings. The PSU is always fixed, even where a controller could drive it.

## Register behavior

* [Winbond W83782D/G](https://media.digikey.com/pdf/Data%20Sheets/Nuvoton%20PDFs/W83782D%2CG.pdf), sections 7.17–18, 7.25–30 and 7.52. Bank 0 registers 5Bh and 5Ah set 8-bit PWM1 and PWM2 duty. PWM2 requires 5Ch bit 3 set and 4Dh bit 4 clear, and takes the FAN3 tach pin. The ISA bus uses the two pins shared with PWM3 and PWM4. Their registers retain writes without driving fans. The motor sees average duty, so changing only the carrier clock has no acoustic effect. A stopped simulated fan or repurposed input reads FFh. The three-bit divisors use 47h, 4Bh and 5Dh.
* [W83781D](https://datasheet4u.com/pdf-down/W/8/3/W83781D-Winbond.pdf#page=36), section 8.17. Both Winbond models allow 4Dh to switch a tach pin to a binary output. The model assumes the suggested PMOS gates on FAN1 and FAN3 and NMOS on FAN2. An active PWM channel takes priority over binary switching.
* [ASUS AS99127F revision 1 on P3B-F](https://docs.kernel.org/hwmon/w83781d.html#pwm). The CPU output follows the unloaded voltage measurements in lm-sensors ticket 2350 for 59h values 80h through 8Fh, normalized to 12 V. Register 5Ah belongs to PWR_FAN. Other ASUS boards with known fan maps expose readings only. Reports for other boards and chip revisions disagree on speed steps and polarity.
* [Genesys GL518SM](https://www.elektron-bbs.de/elektronik/projekte/i2c/gl518sm.pdf), pages 9, 15 and 18. Register 0Fh bit 3 enables the FAN1 thermostat. It switches on above 30 °C and off below 25 °C. Clearing the bit forces on. Register 03h bit 4 removes the FAN2 tach input.
* [GL520SM Linux hwmon driver](https://github.com/torvalds/linux/blob/master/drivers/hwmon/gl520sm.c). The driver writes 0Fh bits 3–2 as 00 for FAN1 on and 01 for off. Other modes leave the fan to host control.

## Board wiring and limits

The board definitions supply the sensor and tach pin order. Except for the P3B-F measurements, output routing is a simulation assumption because the populated switching components and traces on every board revision could not be verified.

* The W83782D maps PWM1 to CPU and PWM2 to chassis on both BE6-II variants, MS-6199VA with the monitor option, and 6GXU. GT694VA and BP6 have only a CPU fan connected in the model. The second CPU header is never used for a chassis fan.
* W83781D binary switching follows the existing tach header assignments on boards with identified pins. GL518SM FAN1 is chassis on AX6BC and CPU on AM-BX133. GL520SM FAN1 is CPU on the Prosignia S31x BX, P6BAT, M773 and P6BAP.
* No independent fan PWM register was identified in the Super I/O families currently emulated in `src/sio`, including [W83977TF](https://datasheet.octopart.com/W83977TF-A-Winbond-datasheet-181529843.pdf), [PC97317](https://bitsavers.org/components/national/geode/National_PC97317_199802.pdf) and [IT8661F](https://www.ardent-tool.com/datasheets/ITE_IT8661F_RF.pdf). General GPIO has no assumed fan connection. The [VT82C686A](https://datasheet.octopart.com/VT82C686A-National-Semiconductor-datasheet-114505.pdf#page=30), [VT82C686B](https://ns.abcelectronique.net/composants/telechargement_datasheet.php?id=1754359&part-number=VT82C686B#page=111) and [SiS5595](https://bitsavers.trailing-edge.com/components/sis/SiS-5595_PCI_System_IO_199712.pdf#page=127) monitor fan inputs. Their tach divisor registers do not change rotor speed.

Run the `hwm_fans` CTest for ISA and SMBus register coverage, including sensor reads, reset, disabled headers, pin multiplexing and the fixed PSU rule.
