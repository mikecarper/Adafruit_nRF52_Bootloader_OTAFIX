# Adafruit nRF52 Bootloader Changelog

## OTAFIX 2.4.17

See the [release notes](docs/release-2.4.17.md) and [RAK3401 test results](docs/rak3401-legacy-handoff.md).

- Finalize matching OEM and 0.9.2 combined updates with legacy metadata.
  Recognize the two known MeshCore erase utilities and run them once.
- Limit Legacy Bluetooth writes to 256 bytes, verify completed writes in
  place and stop dispatching flash operations on a supply warning.
- Recover from rejected Bluetooth starts and full notification queues.
  Report application checksums and startup state over USB and Secure Bluetooth.

- Allow 30 seconds between Legacy serial DFU START and INIT for the erase
  delay that adafruit-nrfutil adds on large images. After INIT, restart
  stalled transfers after 15 seconds without progress. The deadline starts
  again after flash preparation finishes. With USB connected, the bootloader
  reopens the same USB mode for a fresh upload.

## OTAFIX 2.4.16

See the [release notes and test results](docs/release-2.4.16.md).

- Request a faster Bluetooth connection once during data transfer and
  leave time between radio events for flash writes.
- Cancel a disconnected Secure Bluetooth transfer before erase and restart
  the existing app. Recognize healthy MeshCore startups and report the last
  outcome, including rollback reasons, across warm resets.
- Report the installed DFU profile, SoftDevice and storage options over
  USB and Secure Bluetooth for automatic recovery matching.
- Recover stalled Bluetooth updates, preserve the last error across USB
  handoff and report available startup targets and image capacity.
- Allow compatible standard bootloaders to receive a board-specific
  bootloader update over Secure Bluetooth DFU.
- Start a valid app or an available saved slot from idle Bluetooth DFU.
  Enter recovery after repeated application watchdog or lockup resets.
- Resume interrupted external copies, block new erases after a supply
  warning on nRF52840 and show verification and recovery on supported LEDs.
- Pack bootloader code with Thumb-aware Upkr in the existing flash layout.
- Read compressed A/B images on compatible external storage and share one
  XIAO nRF52840 BLE and Sense download.

## OTAFIX 2.4.15

See the [release notes](docs/release-2.4.15.md).

- Show BLE connection, erase, write and verification stages on supported
  displays. During longer writes, show average kB/s and estimated seconds
  remaining. On T-Echo Lite, only the optional build with a trusted public
  key and unsigned updates enabled limits e-paper to the transport label
  and progress bar. It reports errors and restarts through the LED.
- Keep the primary LED solid and show "VERIFIED - REBOOTING" during the
  watchdog wait after saving an application. Other handoffs show "RESTARTING".
- Report a timeout with two LED flashes per group and a failed or interrupted
  transfer with three. Show the reason on the next recovery screen after a
  software retry. A one-use RAM hint carries this across reset.
- Pulse the primary status LED on firmware writes and show a progress bar
  during UF2, serial and BLE updates on supported displays. TFT and OLED
  screens update up to ten times per second, plus the final write. E-paper
  updates at quarter marks when ready. The bar tracks transfer progress.
- Continue USB and Bluetooth recovery without a display if an SPI transfer
  times out. The next boot tries the display again.
- Extend the 15-second BLE startup watchdog to all boards. Preserve any
  application watchdog already running. A bootloader-started watchdog can
  add up to 15 seconds before the application starts.
- Resume SoftDevice updates from the saved staging address after a power
  loss or a change in application base. Check the complete package before
  installing the matching bootloader, including overlapping S140 upgrades.
- Reset on bootloader HardFaults. If BLE startup fails before advertising,
  try a valid application or its pending restore. With neither available,
  probe for a USB host when permitted or retry BLE when USB is locked.
- Restart stalled Legacy serial DFU transfers after 20 seconds without progress.
  This allows the stock Adafruit uploader to pause after START for large images.
  With USB still connected, the bootloader reopens the same USB mode for a fresh
  upload. The deadline starts again after flash preparation finishes.

## OTAFIX 2.4.14

See the [release notes](docs/release-2.4.14.md).

- Reboot from DFU after 12 minutes without firmware-update activity across
  nRF52 targets. Three short taps on a DFU or user button reboot an idle
  bootloader sooner. Active flash writes complete before the idle reset.
- On T1000-E and MeshTracker X1, allow the USB-to-Bluetooth recovery fallback
  after a physical double reset when no USB host enumerates.
- Switch to Bluetooth recovery when an idle UF2 drive is ejected or DFU reboots
  from inactivity and there is no bootable application.
- Secure Bluetooth DFU keeps the existing application intact until the first
  complete data object is buffered and accepted for writing.

## OTAFIX 2.4.13

See the [release notes](docs/release-2.4.13.md).

- Allow manual USB/Legacy BLE bootloader replacement without a separate recovery
  image or OTAFIX manifest. Retain bounds/vectors and recognizable compatibility
  checks; accept compatible XIAO nRF52840 Sense/non-Sense identities interchangeably.
- Validate conflicting UF2 bootloader retransmissions against staged/cache bytes,
  reject duplicate target addresses and allow omitted redundant UICR declarations.
- Let XIAO Sense/non-Sense bridge bootloaders accept either compatible LoRa
  bootloader identity, while binding the payload to its package's exact target
  and hardware ID. This allows two initial bridges followed by one common image.
- Retry a SoftDevice flash-operation timeout up to 100 times with a 100 ms
  delay between attempts. Keep foreground retries working while activation
  settings poll SOC events, and retain queue ownership across BUSY responses.
- Buffer 16 incoming DFU packets during lazy erase and reset the update status
  at the start of each new DFU session.
- Accept approved unsigned format-3 bootloader `.mota` packages as well as
  signed ones. Retain board/layout, payload hash, CRC and handoff validation.
- Leave bootloader code and the MBR parameter page writable after application
  handoff. Continue protecting the MBR itself and bootloader settings. This
  permits application-driven bootloader replacement but removes write-isolation
  protection against a buggy or malicious application.

## OTAFIX 2.4.12 - 2026.10.22

Release notes and current downloads: [OTAFIX 2.4.12](docs/release-2.4.12.md).

- Fix concurrent USB control/MSC stall recovery, bounded rejected OUT draining,
  signed unsupported-SCSI errors, reset/clear-halt state and CDC recovery.
- Retain full RAK4631 internal/RAM/NOR/SD support within the unchanged flash
  envelope and qualify Arm GNU 15.3.Rel1 across the current source profiles.
- Include authenticated RAK15002 application apply with source/host validation;
  physical SD/NOR interruption and power-cut qualification remains outstanding.
- All 38 source profiles pass Make and CMake; nine connected nRF52840 devices
  pass original-application and SoftDevice preservation checks. See the
  [qualification report](docs/hardware-qualification-2.4.12.md) for exact scope.

- Correct the T1000-E active-high button, ignore RESET as a second user button, and require a three-second hold for USB-first recovery. Releasing the qualified hold keeps the USB request; a short wake press starts the application.
- Allow a qualified T1000-E wake hold to enter recovery after System OFF, and leave idle UF2 recovery after the host acknowledges eject. Pending application updates keep their existing validation and completion path.
- Size `CURRENT.UF2` from the installed application's recorded size, including its SoftDevice, with a bounded full-region fallback for unknown sizes. Freeze the mounted file extent so cached writes remain read-only during an update.
- Build merge-queue candidates in CI and avoid relinking unchanged Make builds when packaging changes the build directory.
- Use the upstream PowerShell-based Windows UF2 drive discovery and suppress SCSI completion actions after failed USB commands.
- Backport the nRF52840 USB DMA latch, DMA-safe control requests, and stale OUT recovery fixes. Cancel retired DMA work before reusing buffers, and omit unused isochronous support from CDC/MSC builds to preserve flash space.

- Treat the synthetic `CURRENT.UF2` disk extent as read-only so Windows cached sectors cannot corrupt a new UF2 copy; a saved `CURRENT.UF2` copied back as a new file remains installable.
- Keep TinyUSB shut down after a USB probe falls back to BLE DFU, including delayed SoftDevice power events and direct USB callbacks.
- Remove the bootloader-only DEFLATE experiment, its codec-3 capability, decoder, record buffers and build options after the flash-size investigation. Ordinary CRLE in-place deltas, bootloader updates, USB/QSPI fixes and the flash layout are unchanged; MeshCore radio-transfer compression is unaffected.

## 0.6.2 - 2021.09.10

- Add new board "LED Glasses Driver nRF52840"

## 0.6.1 - 2021.08.04

- Fix failed to upgrade ssue when flashing uf2 with more than 512KB payload
- Increased application reserved from 28KB  to 40KB for nrf52840 to match circuitpython usage. 

## 0.6.0 - 2021.06.19

- Update tinyusb to latest to fix the race condition with control transfer, which could cause failed to connect to DFU Serial occasionally.

## 0.5.1 - 2021.06.02

- more boards support 

## 0.5.0 - 2021.04.04

- Update tinyusb to latest to fix the race condition causing cdc out dropping packet. Which cause DFU failed occasionally
- Add support for Dotstar LED (APA102)
- Add sparkfun_nrf52840_micromod board
- Allow skipping DFU entirely when reset or wakeup from deep sleep
- Fix an issue with OTA when using shared bond with application

## 0.4.1 - 2021.02.17

- Add USB connect timeout for app reset to UF2 or Serial via GPREGRET
- Fix pollution of REGOUT0 reserved bits

## 0.4.0 - 2021.01.19

- Decouple bootloader and softdevice i.e bootloader will always work with and/or without softdevice present. This allows application to pack firmware + softdevice into an uf2/serial for DFU.
- Add self-update feature with update-{board}.uf2. This allow bootloader to update itself easily (requires running bootloader with at least 0.4.0)
- Enlarge the fake FAT disk to ~ 32MB to allow piggy-pack multiple application (different family ID) within the same uf2.
- Support uf2 with family ID = vendor ID + product ID
- Reset into application if there is no USB connection in ~3 seconds.
- Remove DFU idle 300 seconds timeout
- Support power supply configuration with `ENABLE_DCDC_0` and `ENABLE_DCDC_1`
- Add new boards support: nice nano, bast ble, ikigaisense vita, nrf52840 M2, Pitaya Go, AE-BL652-BO, BlueMicro, ADM_B_NRF52840_1

## 0.3.2 - 2020.03.12

- Make sure all pins are in reset state when jumping to app mode.

## 0.3.1 - 2020.03.05
- Correct LED1 for Feather Sense and change volume name to FTHRSNSBOOT.

## 0.3.0 - 2020.01.13

- Upgrade nrfx to v2 for supporting future nrf mcu such as nrf52833, nrf5340
- Upgrade TinyUSB
- New boards support
  - Arduino ble nano 33
  - Adafruit CLUE
  - Raytac MDBT50Q-RX dongle
- Migrate CI to github Action

## 0.2.13 - 2019.09.25

- Fixed button pulldown with Adafruit Circuit Playground Bluefruit, PR #77 thanks to @khanning

## 0.2.12 - 2019.08.22

- Fixed block alignment bug also in dfu_sd_image_validate (single & dual banks), PR #71 thanks to @fanoush
- Added new board: Adafruit Circuit Playground Bluefruit
- Added new board: Adafruit ItsyBitsy nRF52840 Express (WIP)
- Fixed bug in __DOSTIME__ macro, PR #75 thanks to @henrygab

## 0.2.11

- Fixed various FAT issues, thanks to @henrygab
- Added MakerDiary MDK nrf52840 USB dongle support, thanks to @gpshead
- Fixed incorrect button mapping for Feather nRF52840
- NFC pins are forced to GPIO mode by bootloader
- Added Metro nRF52840 Express VID/PID
- Enhance board management
- Added electronut/papyr_support

## 0.2.9

- Fixed incomplete writes on Windows. Upated tinyusb to handle write10 completion, and use it for finalizing dfu process. Will prevent windows error message pop up. This will also give an extra time for flash writing to complete.

## 0.2.8

- Fixed OTA issue with nrfConnect on iOS
- Increased LED conn cycle when ble connected for easier recognition

## 0.2.7

- Fixed PWM psel[1] is not reset
- Fixed #41 move RXD, TXD into board header
- Added Metro nRF52840 Rev A
- Fixed #40 OTA issue with BLE_GAP_EVT_PHY_UPDATE_REQUEST e.g connecting with iPhone X

## 0.2.6

- Fixed copy/restore current.uf2 issue
- Fixed neopixel won't turn off after dfu cdc

## 0.2.5

- Make led pattern more consistent
- Fixed issue nrf52840 not reset properly when upgrading bootloader+sd combo
- Make led pattern more consistent

## 0.2.3

- Fully support Feather nRF52840
- Update bootloader with new led pattern
- Fix #203: return software timer handle
