Fan Controller
==============

Introduction
------------
The Fan Controller drives 4-wire PWM fans from temperatures published by MQTT
temperature sensors, and reports back the duty cycle it applied together with
the speed measured on each fan tachometer.

It provides:

- A web interface for monitoring, configuration and over-the-air firmware updates
- MQTT: subscribes to temperature sensors, publishes status, accepts commands
- A console over UART and TCP for controlling the fans and reading their speed

Hardware
--------
The firmware targets the fan-controller PCB, which carries an ESP32-S3-WROOM-1
and two fan headers. Each fan is driven through a 74LVC2G07 open drain buffer,
so the PWM signal is not inverted, and each tachometer returns through a 1k
series resistor to a node with a 10k pull-up to 3V3 and a 1nF filter capacitor.

===== ========= ================
Fan   PWM       Tachometer
===== ========= ================
FAN1  IO9       IO10
FAN2  IO12      IO13
===== ========= ================

The pin map lives in ``esp32/main/board.h``. ``BOARD_FAN_COUNT`` is set to 1 so
the firmware can be tested on an ESP32-C6-DevKitC-1 with a single fan on IO9 and
IO10; on that board IO12 and IO13 are the USB D-/D+ lines of the built-in
USB-JTAG bridge and must be left alone. Set ``BOARD_FAN_COUNT`` to 2 when
running on the fan-controller PCB.

Installation
------------
Build the code:
  ``npm install
  npm run web:build
  idf.py set-target esp32c6
  idf.py build``

The ``web:build`` step bundles ``esp32/web_src`` into a single self contained
page in ``esp32/main/assets``, which is then embedded in the firmware image. It
has to run at least once before the first ``idf.py build``.

Program the target:
  ``idf.py flash``

Monitor the debug output:
  ``idf.py monitor``

Provisioning
------------
On first boot the device advertises itself over BLE as ``fan-controller-XXXXXX``
where XXXXXX is the last three bytes of the MAC address. Use the ESP SoftAP/BLE
provisioning app with proof of possession ``esp32c6`` to hand it the Wi-Fi
credentials. Once connected it registers the same name as its hostname, so the
web interface is reachable at ``http://fan-controller-XXXXXX``.

Configuration
-------------
All settings are stored in NVS and can be edited from the Config tab of the web
interface or read back with the ``config_show`` console command.

======================= ======================= ==================================================
Setting                 Default                 Description
======================= ======================= ==================================================
MQTT server             192.168.0.253           Broker address
MQTT port               1883                    Broker port
MQTT base topic         fan_controller          Root of the status and command topics
Temperature topic       sensors/+/temperature   Subscription the temperatures arrive on
Control mode            auto                    auto follows the curve, manual holds a fixed speed
Manual duty cycle       50%                     Speed used in manual mode
Minimum duty cycle      20%                     Speed at or below the curve start temperature
Failsafe duty cycle     100%                    Speed used when no temperature is available
Curve start             25.0 C                  Below this the fans run at the minimum duty cycle
Curve full speed        45.0 C                  At or above this the fans run at 100%
Sensor timeout          120 s                   A reading older than this is discarded
Publish interval        10 s                    How often the status is published
======================= ======================= ==================================================

In automatic mode the duty cycle is interpolated linearly between the minimum
duty cycle and 100% as the temperature moves from the curve start to the curve
full speed setting. Several sensors can be subscribed to at once; the hottest
reading that is still within the sensor timeout drives the fans. When no reading
is available at all, for instance because the broker is unreachable, the fans
fall back to the failsafe duty cycle rather than stopping.

MQTT interface
--------------
Temperature payloads may be a bare number or a JSON object carrying the reading
under ``temperature``, ``temp`` or ``value``.

============================== ========= ===================================================
Topic                          Direction Payload
============================== ========= ===================================================
``<temperature topic>``        subscribe Temperature in degrees Celsius
``<base>/fan/<n>/set``         subscribe Duty cycle 0-100, or ``auto`` to leave manual mode
``<base>/mode/set``            subscribe ``auto`` or ``manual``
``<base>/status``              publish   Status JSON, retained
``<base>/available``           publish   ``online``, or ``offline`` as the last will
============================== ========= ===================================================

The status payload looks like this::

  {"mode":"auto","temperature":31.5,"fans":[{"id":1,"pwm":53,"rpm":1420}]}

Console
-------
The console is available on the UART and, once the device is on the network, by
connecting to port 23. ``help`` lists everything.

==================================== ==============================================
Command                              Description
==================================== ==============================================
``fan_pwm [-f <n>] <percent>``       Set the duty cycle, switches to manual control
``fan_speed [-f <n>]``               Read the tachometer in RPM
``fan_status``                       Mode, temperature, duty cycle and RPM per fan
``fan_mode <auto|manual>``           Select temperature driven or manual control
``temperature [<celsius>]``          Show the controlling temperature, or inject one
``config_show``                      Print the stored configuration
==================================== ==============================================

``-f`` selects the fan and defaults to 1, so ``fan_pwm 60`` sets fan 1 to 60%
and ``fan_speed`` reads it back.

REST interface
--------------
============================ ====== ==========================================================
Endpoint                     Method Description
============================ ====== ==========================================================
``/status/get``              GET    Same status JSON as the MQTT status topic
``/info/get``                GET    Hostname, addresses, firmware version and chip details
``/config/get``              GET    Stored configuration
``/config/set``              POST   Update the configuration
``/fan/set``                 POST   ``{"fan":1,"pwm":60}`` or ``{"mode":"auto"}``
``/logs/get``                GET    Recent log output
``/update``                  POST   OTA firmware image, reboots on success
``/reboot``                  POST   Restart the controller
``/ws``                      GET    WebSocket pushing the status whenever it changes
============================ ====== ==========================================================
