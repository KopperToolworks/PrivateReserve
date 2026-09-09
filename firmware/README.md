# Production firmware

Operator image for the LilyGo T-Display-S3 on Board A. PlatformIO env
`tdisplay_s3_prod`.

A prebuilt binary is in [`images/tdisplay_s3_prod.bin`](images/tdisplay_s3_prod.bin).
Rebuild from source if you need a fresh image.

## NO bench calibration

Calibration creep accepts a detected AS5600 magnet with a weak-field warning
when NO bench mode is enabled. Fresh encoder readings remain required; a missing
magnet or strong-field warning still stops calibration. Normal automatic motion
retains the strict magnet check. Open/close marker screens show the magnet status
and retain the sensor-fault reason even if communication subsequently recovers.
To retry after a latched fault, cancel calibration, return to Status, press to
acknowledge the fault, then re-enter calibration. NO bench mode resets on reboot.

Recalibration creep ignores the old encoder travel bounds while seeking new
markers; entering or canceling the stage does not erase the previous locations.
Current, encoder-health, stall, and move-timeout checks still apply. Normal travel
bounds support either encoder polarity, including a negative closed position.
Changing cruise speed requires load-table relearning, not marker recalibration.

## Spring take-up calibration

Stage **7 - Spring take-up** follows stroke entry and precedes load-table learn.
Set the mechanical tension first, empty the racks, and position the door clear
of the open marker with room to move OPEN. The checklist starts a 25% duty OPEN
pulse lasting at most 1.5 seconds after normal relay blanking/settling. PRESS
stops the pulse; HOLD cancels the stage. Encoder health, current, stall, travel,
timeout, and physical open-limit checks remain active. An interrupted pulse
cannot be accepted; PRESS retries through the checklist.

Measure the **spring's additional stretch** during the pulse. After completion,
TURN enters that observation in 1/16-inch increments (0–2 inches), and PRESS
accepts it in RAM. Shaft travel is reference information, not an automatic flex
measurement. Review and save persists the inches, derived counts, and test duty.
Canceling preserves the previous measurement. Every accepted retest marks the
load tables stale, since mechanical tension may have changed.

Counts per inch use the absolute signed **open-to-close marker span**, divided
by the entered marker-to-marker stroke. Upgrading an older calibration preserves
its markers but requires stroke entry again because the old screen measured to
the seated stop. Changing markers or stroke invalidates spring calibration.

This implements measurement and storage from the spring-coupling plan. Automatic
spring compensation, door-pace tuning, and changes to inrush/envelope thresholds
are not implemented by this stage.

## Status-page rocker control

- Short press: start a complete move immediately; release continues it.
- Hold for 400 ms or longer: release requests normal deceleration to a stop.
- New press in the commanded direction while moving: stop using half the normal
  deceleration time (1.5 seconds when normal deceleration is 3 seconds).
- Opposite press: decelerate from current duty to zero, wait for current decay
  and relay blanking/settling, then accelerate in the requested direction.
  Releasing a held reversal cancels its pending restart and stops smoothly.
- Both directions asserted: immediate PWM stop; return both to center before
  another command. Destination limits and faults also stop PWM immediately.

Rocker motion suppresses bottle-key commands. Leaving Status for a menu requests
a normal stop. Calibration/position/fault prerequisites remain in force; this is
not a calibration-independent override. Timing describes the PWM command, not
measured leaf stopping distance through the spring coupling.

## SoftAP (no site Wi-Fi yet)

| Item | Value |
|------|-------|
| Name | `PrivateReserve` |
| Password | `reserved` |
| HTTP | `http://192.168.4.1/` |
| Set site Wi-Fi | `http://192.168.4.1/wifi` |

The join password is on the LCD (Settings → Network).

## Build and flash

```bash
cd client/firmware
../../bin/pio run -e tdisplay_s3_prod
../../bin/pio run -e tdisplay_s3_prod -t upload --upload-port /dev/ttyACM0
```

After the board has joined site Wi-Fi:

```bash
../../bin/pio run -e tdisplay_s3_prod_ota -t upload
```

OTA host is `private-reserve.local`. Auth is `reserve-ota` in
[`src/wifi_secrets.h`](src/wifi_secrets.h) unless you change it.

That file is committed here. Station SSID and password are empty. SoftAP
name and password are the public defaults (`PrivateReserve` / `reserved`).
Do not put a site network in this copy.

## Remote AS5600 (XIAO UART bridge)

Full wiring and protocol: [`../../docs/XIAO_UART_AS5600.md`](../../docs/XIAO_UART_AS5600.md).

**Bring-up order**

1. **XIAO + AS5600 only (USB power)** — verify local I²C from repo `firmware/`:

```bash
cd ../firmware
../bin/pio run -e xiao_as5600_i2c_test -t upload --upload-port /dev/ttyACM0
../bin/pio device monitor -b 115200
```

2. **XIAO bridge** — still from `firmware/`; powers from Board A 5V when field-wired:

```bash
../bin/pio run -e xiao_as5600_bridge -t upload --upload-port /dev/ttyACM0
```

3. **T-Display receiver** — bench LCD test (optional) from `firmware/`:

```bash
../bin/pio run -e tdisplay_s3_as5600_uart -t upload --upload-port /dev/ttyACM1
```

4. **Production image** — from `client/firmware/`:

```bash
cd ../client/firmware
../../bin/pio run -e tdisplay_s3_prod_uart -t upload --upload-port /dev/ttyACM1
```

Field cable: XIAO **D6 TX** → Board A **T9 / GPIO44**; **GND**; **5V** from **T15/T14**.
AS5600 on XIAO **D4/D5** + **3V3**.

OTA: `tdisplay_s3_prod_uart_ota`
