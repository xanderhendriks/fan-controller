# Fan Controller

## Introduction

The Fan Controller drives 4-wire PWM fans from temperatures read by two wired
DS18B20 probes on the board, and reports back the duty cycle it applied together
with the speed measured on each fan tachometer.

The project started in a kitchen cabinet above the fridge. That cabinet holds
the NUC, the PoE network switch, the NBN internet modem, the network router, the
Zigbee router and the TV tuners, and all of them generate heat. The Fan
Controller was created to keep that equipment cool in summer.

![The equipment cabinet above the fridge, with the rear grille, the fan cassette and the cabinet sensor marked](images/cabinet.jpg)

The fan cassette, at the top on the right, extracts air from the cabinet into
the roof cavity, and air from behind the cabinet replaces it through the rear
grille at the back on the left. The flow runs this way because the air in the
roof cavity is often much hotter than the cabinet. For the same reason the fan
cassette has a damper lid of mylar flaps: they lift when the fans blow, and drop
shut when the fans stop, so hot air cannot come down from the roof cavity.

The cabinet temperature sensor hangs right next to the fan cassette. The second
temperature sensor is mounted behind the cabinet, in the air the fans draw in
through the rear grille.

The PCB sits above the cabinet. It is powered by the USB power supply through
one of the USB connectors on the patch panel. Connecting that USB connector to a
computer instead gives access for programming the ESP32 and to the console.
A computer cannot supply the +12V the fans need, so the controller detects the
undervoltage and leaves the fans uncontrolled while it is connected (see
[Configuration](#configuration)).

It works from two sensors with different jobs: one inside the cabinet, which is
the temperature being regulated, and one in the air the fans draw in, which is
the coldest the cabinet could ever be driven to.

It provides:

- A web interface for monitoring, configuration and over-the-air firmware updates
- MQTT: publishes status and both probe temperatures, accepts commands
- A console over USB and TCP for controlling the fans and reading their speed

The Control tab of the web interface shows both temperatures, the +12V rail,
the duty cycle and the measured speed of each fan:

<img src="images/web_interface.png" alt="The Control tab of the web interface" width="500">

## Hardware

The firmware targets the fan-controller PCB, which carries an ESP32-S3-WROOM-1
and two fan headers. One shared PWM output feeds both fans through a 74LVC2G07
open drain buffer, so the control signal is not inverted and both fans always
run at the same speed. Each fan reports back on its own tachometer, which
returns through a 1k series resistor to a node with a 10k pull-up to 3V3 and a
1nF filter capacitor.

<!-- Renders from the latest PCB release; update the links when a new pcb-v* tag is released. -->
| Top | Bottom |
| --- | --- |
| ![PCB top](https://github.com/xanderhendriks/fan-controller/releases/download/pcb-v1.0/fan_controller_1.0_top.png) | ![PCB bottom](https://github.com/xanderhendriks/fan-controller/releases/download/pcb-v1.0/fan_controller_1.0_bottom.png) |

The production files for each board revision are attached to its
[PCB release](https://github.com/xanderhendriks/fan-controller/releases?q=pcb-v&expanded=true).

| Signal              | Pin  |
| ------------------- | ---- |
| FAN_PWM (both fans) | IO21 |
| FAN1_TACH           | IO38 |
| FAN2_TACH           | IO14 |

The pin map lives in `esp32/main/board.h`. None of these pins collide with the
ESP32-S3 native USB lines (IO19/IO20), the strapping pins (IO0/3/45/46) or the
module's flash and PSRAM, so the same map works on an ESP32-S3-DevKit-Lipo and
on the fan-controller PCB.

### Wired temperature probes

Two JST-XH connectors take DFRobot DFR0198 waterproof DS18B20 probes, each on
its own 1-Wire bus with a 4.7k pull-up to the filtered +3.3V_SENS rail. Probe
wiring: pin 1 black (GND), pin 2 yellow (DATA), pin 3 red (VCC).

| Connector       | Sensor  | Pin  | Notes                       |
| --------------- | ------- | ---- | --------------------------- |
| J5 TEMP CABINET | Cabinet | IO41 | Temperature being regulated |
| J3 TEMP FRIDGE  | Intake  | IO1  | Air the fans draw in        |

The probes are read every 5 seconds at 12-bit resolution. They can be plugged
in or pulled out at any time: an empty connector is searched again every 30
seconds, and a probe that misses three reads in a row is dropped and its reading
cleared, so the web interface and MQTT show no value rather than a stale one; a
missing cabinet reading puts the fans on the failsafe duty cycle. The probes are
the only temperature source; each reading is also published over MQTT (see
below). A value injected with `temperature -c`/`-i` is overwritten by the
next probe reading.

On a bare devkit the internal pull-up is enabled, which is enough for a probe
on a short lead; add a 4.7k pull-up to 3V3 for the 90cm DFR0198 lead.

## Flash layout and A/B updates

The project is built for an 8MB flash with two equal OTA slots of 0x3F0000, so
an update is always written to the slot that is not running.

`CONFIG_ESPTOOLPY_FLASHSIZE` in `esp32/sdkconfig.defaults` and the two OTA
offsets in `esp32/partitions.csv` have to agree with each other *and* with the
hardware. A board whose flash is smaller than the size recorded in the image
header refuses to start, asserting in `__esp_system_init_fn_init_flash` long
before `app_main` runs, which looks like an unexplained boot loop.

`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` makes the bootloader start an image
written by OTA on trial. `ota_rollback_init()` is called at the end of
`app_main()` and confirms the image once it has stayed up for 60 seconds; if
it crashes before that, the next boot reverts to the previous image on its own.
The Info tab shows whether the running image is on trial or confirmed.

Note that a serial flash does not go through the trial, so it is always the way
to recover a board whose both slots are bad.

Editing `sdkconfig.defaults` has no effect once `sdkconfig` exists, because
the defaults only seed it the first time. Delete `esp32/sdkconfig` to pick up
a change:

```sh
rm -f esp32/sdkconfig esp32/sdkconfig.old && idf.py build
```

## Installation

Build the code:

```sh
npm install
npm run web:build
idf.py set-target esp32s3
idf.py build
```

The `web:build` step bundles `esp32/web_src` into a single self contained
page in `esp32/main/assets`, which is then embedded in the firmware image. It
has to run at least once before the first `idf.py build`.

Program the target over the ESP32-S3's built-in USB-Serial-JTAG port, which
shows up as `/dev/ttyACM0`:

```sh
idf.py -p /dev/ttyACM0 flash
```

Monitor the debug output on the same port:

```sh
idf.py -p /dev/ttyACM0 monitor
```

On WSL2, attach the board with `usbipd attach --wsl --busid <BUSID> --auto-attach`
so it comes back after every reset during flashing.

## Provisioning

On first boot the device advertises itself over BLE as `fan-controller-XXXXXX`
where XXXXXX is the last three bytes of the MAC address. Use the ESP SoftAP/BLE
provisioning app with proof of possession `nxs` to hand it the Wi-Fi
credentials. Once connected it registers the same name as its hostname, so the
web interface is reachable at `http://fan-controller-XXXXXX`.

## Configuration

All settings are stored in NVS and can be edited from the Config tab of the web
interface or read back with the `config_show` console command.

| Setting              | Default        | Description                                         |
| -------------------- | -------------- | --------------------------------------------------- |
| MQTT server          | 192.168.0.253  | Broker address                                      |
| MQTT port            | 1883           | Broker port                                         |
| MQTT base topic      | fan_controller | Root of the status and command topics               |
| Cabinet sensor topic | (see below)    | Where the cabinet probe reading is published        |
| Intake sensor topic  | (see below)    | Where the intake probe reading is published         |
| Control mode         | auto           | auto follows the curve, manual holds a fixed speed  |
| Manual duty cycle    | 50%            | Speed used in manual mode                           |
| Minimum duty cycle   | 20%            | Speed at or below the curve start temperature       |
| Failsafe duty cycle  | 100%           | Speed used when no temperature is available         |
| Curve start          | 25.0 C         | Below this the fans run at the minimum duty cycle   |
| Curve full speed     | 45.0 C         | At or above this the fans run at 100%               |
| Minimum useful delta | 2.0 C          | Cabinet minus intake below which cooling is futile  |
| Sensor timeout       | 1800 s         | A reading older than this is discarded              |
| Publish interval     | 10 s           | How often the status and temperatures are published |
| Minimum +12V rail    | 10.8 V         | Below this the fan PWM is not written               |
| Maximum +12V rail    | 13.2 V         | Above this the fan PWM is not written               |

The two sensor topics default to those of the Zigbee sensors the probes
replaced, so whatever consumed those sensors keeps receiving readings:

```text
Cabinet: zigbee2mqtt/kitchen/server-cupboard
Intake:  zigbee2mqtt/kitchen/cavity-above-fridge
```

In automatic mode the duty cycle is interpolated linearly between the minimum
duty cycle and 100% as the cabinet temperature moves from the curve start to the
curve full speed setting.

The intake sensor then gates that result. The fans can only ever pull the
cabinet down towards the air they draw in, so when the cabinet is less than the
minimum useful delta above the intake there is almost nothing to win and the
fans drop back to the minimum duty cycle instead of running up for no benefit.
That gate is lifted once the cabinet reaches the curve full speed temperature,
where moving whatever air is available matters more than efficiency.

When no cabinet reading is available at all, for instance because the cabinet
probe is unplugged, the fans fall back to the failsafe duty cycle.

The fan PWM is only written while the +12V rail measured on +12V_SENSE lies
inside the configured window, with 0.3 V of hysteresis once released. On a USB
PD host that only offers 5V, or without a fan supply, the output is left as it
is, which after power-up is 0%. The Control tab shows the rail and whether the
PWM is released or held, and every change is logged.

## MQTT interface

The probe temperatures are published every publish interval, and on connecting,
as `{"temperature":27.3}`, the shape zigbee2mqtt used for the sensors these
topics belonged to. They are not retained, and a probe without a current reading
publishes nothing. The controller no longer subscribes to these topics.

| Topic                    | Direction | Payload                                           |
| ------------------------ | --------- | ------------------------------------------------- |
| `<cabinet sensor topic>` | publish   | `{"temperature":<cabinet probe C>}`               |
| `<intake sensor topic>`  | publish   | `{"temperature":<intake probe C>}`                |
| `<base>/pwm/set`         | subscribe | Duty cycle 0-100, or `auto` to leave manual mode  |
| `<base>/mode/set`        | subscribe | `auto` or `manual`                                |
| `<base>/status`          | publish   | Status JSON, retained                             |
| `<base>/available`       | publish   | `online`, or `offline` as the last will           |

The status payload looks like this:

```json
{"mode":"auto","pwm":53,"cabinet_c":31.5,"intake_c":22.0,
 "fans":[{"id":1,"rpm":1420},{"id":2,"rpm":1380}],
 "supply_v":12.25,"supply_ok":true}
```

The `fans` array carries the measured speed of each fan, so both tachometer
readings are available from the one retained status topic.

## Home Assistant

Home Assistant uses the MQTT topics above to show the controller's status and
to control it. Its fan controller card shows the mode, the duty cycle, both
temperatures and the speed of each fan, and lets you change the control mode and
set the fan speed:

![The fan controller card in Home Assistant](images/home_assistant_control.png)

The graphs below show one warm day. The top graph has the server cabinet and
the cavity above the fridge, which the intake sensor reports, next to the
outdoor, living room and fridge temperatures. Below it are the roof cavity
temperature and the speed of both fans.

![Temperatures and fan speeds in Home Assistant over one day](images/home_assistant_graphs.png)

Throughout the day the fans held the cabinet at about 33 °C while the roof
cavity peaked at about 49 °C, which is why the air is extracted into the roof
cavity and not drawn from it.

Around 4 PM the fans were switched off to see what would happen. Within about
an hour the cabinet rose from 33 °C to 40 °C, and the cavity above the fridge
warmed up with it. Once the controller was back in automatic mode it ran the fans
up to about 2,000 RPM, and the cabinet was back at about 34 °C within roughly a
quarter of an hour, after which the fans settled back to their usual speed.

## Console

The console is available on the USB-Serial-JTAG port and, once the device is on
the network, by connecting to port 23. To move it back to UART0, drop
`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG` from `esp32/sdkconfig.defaults`. `help` lists everything.

| Command                           | Description                                         |
| --------------------------------- | --------------------------------------------------- |
| `fan_pwm <percent>`               | Set the duty cycle, switches to manual control      |
| `fan_speed [-f <n>]`              | Read the tachometer in RPM                          |
| `fan_status`                      | Mode, both temperatures, duty cycle and RPM per fan |
| `fan_mode <auto\|manual>`         | Select temperature driven or manual control         |
| `temperature [-c <c>] [-i <c>]`   | Show both sensors, or inject a cabinet/intake reading |
| `config_show`                     | Print the stored configuration                      |
| `supply`                          | Measure the +12V fan rail on IO4 (+12V_SENSE)       |

Both fans share one PWM output, so `fan_pwm 60` drives them both at 60%.
`-f` selects which tachometer to read and defaults to 1, so `fan_speed -f 2`
reports the speed of FAN2.

## REST interface

| Endpoint       | Method | Description                                             |
| -------------- | ------ | ------------------------------------------------------- |
| `/status/get`  | GET    | Same status JSON as the MQTT status topic               |
| `/info/get`    | GET    | Hostname, addresses, firmware version and chip details  |
| `/config/get`  | GET    | Stored configuration                                    |
| `/config/set`  | POST   | Update the configuration                                |
| `/fan/set`     | POST   | `{"pwm":60}` or `{"mode":"auto"}`                       |
| `/logs/get`    | GET    | Recent log output                                       |
| `/update`      | POST   | OTA firmware image, reboots on success                  |
| `/reboot`      | POST   | Restart the controller                                  |
| `/ws`          | GET    | WebSocket pushing the status whenever it changes        |

## Mechanical parts

The printed parts are modelled in build123d under `mechanical/`, one folder
per part. Each script writes STEP and STL files (and DXF outlines for cut parts)
to an `out/` folder next to it, with every file name starting with the part's
name:

| Script                                                    | Part                                      |
| --------------------------------------------------------- | ----------------------------------------- |
| `mechanical/fan_cassette/fan_cassette.py`                 | Two-fan exhaust cassette with damper lid  |
| `mechanical/rear_exhaust_grille/rear_exhaust_grille.py`   | Snap-in grille for the cabinet back panel |
| `mechanical/pcb_enclosure/pcb_enclosure.py`               | Snap-fit box for the fan controller PCB   |

<!-- Renders from the latest mechanical release; update the links when a new mech-v* tag is released. -->
| Fan cassette | Rear exhaust grille | PCB enclosure |
| --- | --- | --- |
| ![Fan cassette top](https://github.com/xanderhendriks/fan-controller/releases/download/mech-v1.1/fan_cassette_top-1.1.png) | ![Rear exhaust grille back](https://github.com/xanderhendriks/fan-controller/releases/download/mech-v1.1/rear_exhaust_grille_back-1.1.png) | ![PCB enclosure closed](https://github.com/xanderhendriks/fan-controller/releases/download/mech-v1.1/pcb_enclosure_closed-1.1.png) |
| ![Fan cassette bottom](https://github.com/xanderhendriks/fan-controller/releases/download/mech-v1.1/fan_cassette_bottom-1.1.png) | ![Rear exhaust grille front](https://github.com/xanderhendriks/fan-controller/releases/download/mech-v1.1/rear_exhaust_grille_front-1.1.png) | ![PCB enclosure open](https://github.com/xanderhendriks/fan-controller/releases/download/mech-v1.1/pcb_enclosure_open-1.1.png) |

The STL, STEP and DXF files and the cutting templates are attached to each
[mechanical release](https://github.com/xanderhendriks/fan-controller/releases?q=mech-v&expanded=true).

The cassette and the grille each have a `cutting_template.py` next to them,
which writes a 1:1 PDF template for the hole in the cabinet. The templates take
their dimensions from the part script, so they always match the part. Print them
at 100 % / "Actual size" and check the scale bars before cutting.

`pcb_enclosure.py` takes the PCB's STEP export (attached to every PCB release)
as an optional argument. It then checks the enclosure against every component
on the board, the plugs and the assembly path, and exits with an error if
anything collides:

```sh
cad-python mechanical/pcb_enclosure/pcb_enclosure.py fan_controller_1.0.step
```

`mechanical/render_previews.py` renders two PNG views of each design into its
`out/` folder; give it the PCB STEP export to show the board in the
enclosure. The mechanical release shows them in its notes.

The devcontainer has build123d and the OCP CAD Viewer bridge installed in a
separate Python environment, so they cannot disturb ESP-IDF. Run the scripts
with `cad-python`, for example:

```sh
cad-python mechanical/rear_exhaust_grille/rear_exhaust_grille.py
```

With the OCP CAD Viewer extension open, the part is also shown in VS Code.
