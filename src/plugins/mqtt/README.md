# OnStepX/OCS MQTT Plugin

## Overview

The MQTT Plugin creates a bi-directional bridge between MQTT and OnStepX/OCS. It receives MQTT messages in command format, processes them, and publishes both the received command and the response. It also broadcasts commands received from other command channels (USB, Serial, etc.) to MQTT for monitoring.

This plugin works with both:
- **OnStepX**: Telescope mount control system
- **OCS**: Observatory Control System (roof, dome, power, weather, lighting, thermostat)

## Features

- **Dual Platform Support**: Works with both OnStepX and OCS without modification
- **Platform Independent**: Works on every board OnStepX/OCS can network: ESP32 WiFi, W5100/W5500 Ethernet (Teensy, STM32, RP2040, ESP32, etc.) and the Teensy 4.1's built-in Ethernet
- **No extra libraries**: Has its own small MQTT client; PubSubClient isn't needed
- **Bi-directional Communication**: Receive commands via MQTT and send responses back
- **Command Broadcasting**: Echo commands from any channel (MQTT, USB, Serial, etc.)
- **Non-Interfering**: Does not capture or block responses to other command channels
- **Slightly Secure Authentication**: Username and password authentication support
- **Auto-Reconnection**: Automatic reconnection to MQTT broker on connection loss
- **Connection Status Monitoring**: Online/offline status via Last Will and Testament
- **Reconnection Notifications**: Messages published when connection is restored after loss
- **Message Loss Warning**: Automatic notification when connection restored indicating potential message gaps
- **Quality of Service**: QoS 1 (at-least-once delivery) for commands, QoS 0 for echo responses
- **Serial-identical replies**: Commands from MQTT are run the way a serial command channel runs them and get the same replies (`1`/`0`, framed values, `:GE#`)
- **Never stalls the controller**: Nothing in the plugin waits for the network, on any board, so an unreachable, slow or hung broker can't hold up OnStepX/OCS (see "How it works")
- **Retained commands don't repeat**: A retained command left on the broker isn't run again each time the plugin connects
- **Configurable Topics**: Separate topics for commands, responses, echoes, and status

## Requirements

- OnStepX or OCS controller on any supported platform
- Network connection configured (WiFi or Ethernet depending on platform)
- MQTT broker accessible on the network, at a fixed IP address (host names aren't looked up)

## Installation

Copy the `/mqtt` directory into the appropriate plugins directory:
 - **OnStepX**: `OnStepX/src/plugins`
 - **OCS**: `OCS/src/plugins`

Add an entry in `Plugins.config.h` (identical for both OnStepX and OCS):

```cpp
#define PLUGIN1                       mqtt
#define PLUGIN1_COMMAND_PROCESSING    ON
#include "mqtt/Mqtt.h"
```
The plugin can be any of PLUGIN1 to PLUGIN8. Commands received over MQTT go through the controller's full command processing, other plugins included, wherever the MQTT plugin is in the list. PLUGINn_COMMAND_PROCESSING must be ON: that is how commands from other channels reach the echo topic.

Configure the plugin in the settings section at the top of `mqtt/Mqtt.h`, laid out like `Config.h`. All MQTT settings are set there. Every setting is checked when the firmware is built (see `mqtt/MqttValidate.h`), so a mistyped broker IP address, a bad device ID or an out-of-range number stops the build with a message naming the setting.

```cpp
#define MQTT_BROKER_HOST       "192.168.1.100"   // Your MQTT broker's IP address
#define MQTT_BROKER_PORT       1883              // MQTT broker port
#define MQTT_USERNAME          "onstep"          // MQTT username
#define MQTT_PASSWORD          "password"        // MQTT password
```

**For multiple controllers on the same network:**

By default, the plugin uses `HOST_NAME` (from your main Config.h) to create unique MQTT topics. This allows multiple controllers to connect to the same broker without conflicts.

If you need to override the device identifier (e.g., to use different names for MQTT than your network hostname), change its line in `mqtt/Mqtt.h`:

```cpp
#define MQTT_DEVICE_ID        "Telescope" // HOST_NAME, Topic prefix ...
```

Example multi-controller setup:
- **Main telescope mount**: Uses `HOST_NAME` → topics like `Telescope/cmd`
- **Auxiliary devices**: Override with `#define MQTT_DEVICE_ID "Auxiliary"` → topics like `Auxiliary/cmd`
- **Observatory control**: Override with `#define MQTT_DEVICE_ID "Observatory"` → topics like `Observatory/cmd`

**Important**: MQTT_DEVICE_ID must contain only letters (A-Z, a-z), numbers (0-9), underscore (_), and hyphen (-). Spaces and other characters stop the build with an error naming the setting.

## Configuration

### MQTT Broker Settings

Set these in `Mqtt.h` to match your MQTT broker:

- `MQTT_BROKER_HOST`: IP address of your MQTT broker, e.g. `"192.168.1.100"`. A host name isn't accepted: looking one up would make the controller wait for DNS. If it isn't an IP address the plugin reports an error at start-up and stays off
- `MQTT_BROKER_PORT`: Port number, 1 to 65535 (default: 1883 for non-SSL)
- `MQTT_USERNAME`: Username for MQTT authentication (leave as empty string `""` if no auth)
- `MQTT_PASSWORD`: Password for MQTT authentication (leave as empty string `""` if no auth)

### MQTT Topics

The plugin creates topics using the device identifier (MQTT_DEVICE_ID or HOST_NAME):

- `<device-id>/cmd`: Subscribe to this topic to send commands
- `<device-id>/response`: Responses to commands are published here
- `<device-id>/echo`: All commands (from MQTT and other channels) are echoed here
- `<device-id>/status`: Online/offline status messages


This allows you to:
- Send commands to specific controllers
- Monitor all controllers from a single MQTT client
- Coordinate operations between controllers
- Use wildcards to subscribe to groups (e.g., `+/status` for all status messages)

**Connection Status and Reliability:**

The plugin monitors connection health and provides status information:

- **Last Will and Testament**: The broker automatically publishes "offline" to the status topic if the controller disconnects unexpectedly
- **Reconnection Messages**: When connection is restored after loss, a message is published to the echo topic indicating downtime duration and potential message loss
- **QoS 1 Delivery**: Commands are subscribed with QoS 1, so a command the broker has accepted while the plugin is connected is delivered even if a packet is lost. The plugin connects with a clean session, so commands published while it is offline are discarded by the broker, not queued

### Connection Settings

None of these wait: each is a deadline the plugin checks on its next pass.

- `MQTT_RECONNECT_DELAY`: Time in milliseconds before retrying a failed connection, 100 to 60000 (default: 5000). The wait doubles after each failed attempt. A working connection that drops is retried straight away
- `MQTT_RECONNECT_DELAY_MAX`: Longest wait between reconnection attempts in milliseconds, `MQTT_RECONNECT_DELAY` to 3600000 (default: 60000)
- `MQTT_CONNECT_TIMEOUT`: Longest time in milliseconds for the TCP connection to the broker to open, 100 to 60000 (default: 5000)
- `MQTT_RESPONSE_TIMEOUT`: Longest time in milliseconds for the broker to answer a connect, subscribe or ping, 100 to 60000 (default: 5000)
- `MQTT_WRITE_STALL`: If the broker takes nothing that is waiting to be sent for this many milliseconds, the connection is dropped and remade, 100 to 60000 (default: 5000). This catches a broker that has stopped reading
- `MQTT_KEEPALIVE`: MQTT keepalive interval in seconds, 1 to 65535 (default: 60)
- `MQTT_ETHERNET_CONNECT_TIMEOUT`: W5100/W5500 only: the longest a connection attempt can hold up the controller, in milliseconds, 1 to 1000 (default: 15). Closing a connection can take as long. Raise it only if the broker is on a slow or distant network. See "How it works"

The defaults above are the values `Mqtt.h` ships with. Every setting must be present in `Mqtt.h`: there are no fallback values.

**Quality of Service (QoS):**

- **Incoming commands** (subscription): QoS 1. Commands sent to the controller while it is connected arrive at least once. Commands sent while it is offline are discarded by the broker, not delivered later (clean session)
- **Outgoing messages** (publications): QoS 0. Responses, echoes and status messages are sent without a delivery guarantee, so they can be lost if the connection drops

## Usage

### Sending Commands

Publish commands to the `<device-id>/cmd` topic in standard command format with colon prefix and hash suffix.

- A command without the `:` or the `#` (for example `GVP`) has them added. Leading and trailing white space is ignored.
- One message can carry several commands (`:GR#:GD#`); each gets its own response, in order.
- A message may be up to 80 characters, the same limit as a serial command channel. A longer message, or one containing a NUL, is not run: the response is `0` and the echo topic says why.
- Checksummed commands (`;...` framing) work as they do on a serial channel.

**Single Controller Examples** using mosquitto_pub:

```bash
# Send to telescope controller (assuming HOST_NAME or MQTT_DEVICE_ID is "Telescope")
mosquitto_pub -h 192.168.1.100 -u onstep -P password -t "Telescope/cmd" -m ":GVP#"
```
```bash
# Get safety status
mosquitto_pub -h 192.168.1.100 -u onstep -P password -t "Observatory/cmd" -m ":Gs#"

```

### Receiving Responses

Subscribe to `<device-id>/response` to receive command responses:

```bash
# Single controller
mosquitto_sub -h 192.168.1.100 -u onstep -P password -t "Telescope/response"

# Multiple controllers - use wildcards
mosquitto_sub -h 192.168.1.100 -u onstep -P password -t "+/response"
```

Each command sent over MQTT gets exactly the reply a serial client would get for it, including the `#` frame where a serial channel adds one:
- Commands that return a value reply with the value, e.g. `12:34:56#`
- Commands with a numeric reply reply `1` on success and `0` on failure
- Unknown commands, and commands that fail, reply `0`; `:GE#` then returns the error code, as it does on a serial channel (each channel has its own last error)
- Commands that reply nothing on a serial channel (e.g. `:Q#`) publish an empty response, so every command still gets one

If commands arrive faster than they can be run (up to 8 can wait), the plugin stops reading from the broker until there's room, so the broker holds the rest; none are dropped. In testing, 300 commands sent at once were all answered.

The `Source` field indicates where the command originated:
- `MQTT`: Command received via MQTT (includes response)
- `OTHER`: Command received from another channel such as USB or Serial

**Note**: Commands from MQTT show both the command and response. Commands from OTHER sources only show the command; their responses are sent directly to the originating channel (USB, Serial, etc.) and are not captured by the plugin due to the command processing architecture.

If the echo queue overflows (many commands on other channels while the network is slow), the plugin publishes `WRN: n echoes or responses were not published (queue full)` instead of blocking.

**Retained commands:**

A command published with the retain flag set stays on the broker and is delivered again every time the plugin connects: after every broker restart, network drop and controller restart. The plugin runs such a command once, when it is published (the broker passes it on live, like any other), but never from the broker's retained store: a stored copy delivered when the plugin connects is reported as `Ignored: <command>, Source: MQTT (retained, not run)` on the echo topic instead. The retained message stays on the broker until whoever published it removes it (publish an empty retained message to the command topic).

**Connection Events:**

The echo topic also publishes connection state events:
```
Connection restored after 45 seconds - commands and responses during this period were not published to MQTT
```

This message appears when MQTT connection is restored after being lost, indicating:
- How long the connection was unavailable
- That there may be gaps in the MQTT message stream during that period
- Commands from other channels (USB, Serial) continued to work during the outage

### Status Monitoring

Subscribe to `<device-id>/status` to monitor connection status:

```bash
# Single controller
mosquitto_sub -h 192.168.1.100 -u onstep -P password -t "Telescope/status"

# All controllers
mosquitto_sub -h 192.168.1.100 -u onstep -P password -t "+/status"
```

Status values:
- `online`: MQTT plugin is connected to the broker
- `offline`: MQTT plugin has disconnected (Last Will and Testament message)

**Last Will and Testament:**

The plugin uses MQTT's Last Will feature to automatically publish "offline" status if:
- Controller loses power
- Network connection lost
- Controller crashes
- Any ungraceful disconnection

When connection is restored, "online" status is published immediately. For graceful disconnections with reconnection, check the echo topic for detailed timing information.

## How it works

- **Network side.** A priority 7 OnStepX/OCS task (the lowest) runs every 10 ms. Each pass is short: it moves the connection on a step if needed, sends what the network will take now, and reads what has already arrived. The plugin has its own small MQTT client for this, so no library call can wait for the broker. Every wait (connecting, the broker's answers, a broker that stops reading) is a deadline checked on later passes. Outgoing messages are built in a 1 KB buffer and sent as the network accepts them.
- **Per network:**
  - ESP32 WiFi: non-blocking lwIP sockets. Nothing waits.
  - Teensy 4.1 built-in Ethernet (NativeEthernet): non-blocking connect. Nothing waits.
  - W5100/W5500 (Arduino Ethernet / EthernetX): the library can only connect by waiting, so a connection attempt holds up the controller for up to `MQTT_ETHERNET_CONNECT_TIMEOUT` (15 ms) when the broker doesn't answer, and closing a connection can take as long. On a mount, no connection attempt is started while it slews, and failed attempts back off to one a minute.
  - On every network, writes are limited to the space the network has free, so a library never waits to send.
- **Command side.** A priority 5 task (the priority of the serial command channels) runs one MQTT command every 2 ms at most, using the same parser and reply rules as a serial channel, and queues the reply for publishing.
- **Echoes.** The plugin's command processing hook only copies each command from another channel into a queue; it never touches the network.
- **Start-up** doesn't wait for the broker: the first connection is made by the network side once the controller is running.

## Security Considerations

**IMPORTANT**: This plugin stores MQTT credentials in **plain text** in the `Mqtt.h` file.

Anyone who can publish to `<device-id>/cmd` can send any command the controller accepts, the same as a serial or WiFi client: goto, park, unpark, tracking, settings, and reset. The connection to the broker is not encrypted (no TLS). Use a broker that requires a username and password, limit which users may publish to the command topic with the broker's access control list, and don't expose the broker outside your network.

The echo topic publishes every command from every channel, including any settings a client sends.

## License

This plugin follows the same GPL-3.0 license as OnStepX.

## Support

Originally written by claude.ai wrestled into submission by Ed Lee
https://github.com/LuckyEddie47/OnStepX-Plugins

Tested with:
- 
- OCS          3.12j
- OnStepX      10.25n
- Mosquitto    2.0.18
- MQTTX        1.12.1

## Version History

- V1.0 Initial release
- V1.1 Own non-blocking MQTT client (PubSubClient no longer used) so the network never holds up the controller on any board, serial-identical replies, retained commands ignored, broker given by IP address, backoff on reconnection, non-blocking echo queue