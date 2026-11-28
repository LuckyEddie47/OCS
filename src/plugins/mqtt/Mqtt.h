// ======================================================================================
// MQTT Plugin for OnStepX and OCS
// This plugin creates a bi-directional bridge between MQTT and OnStepX/OCS commands.
// It receives MQTT messages in command format and publishes both the received command
// and the response. It also broadcasts commands received from other command channels.
//
// Design (see README.md, "How it works"):
//  - Nothing in the plugin waits for the network. Its own small MQTT client (MqttClient)
//    sends only what the network takes now and reads only what has already arrived, and
//    runs as a priority 7 task. A slow, hung or missing broker can't stall the main loop.
//  - Commands received over MQTT are run by a priority 5 task, one per pass, exactly as a
//    serial command channel runs them, and get the same replies a serial client would.
//  - Commands from other channels are queued for publishing, never published in place.
// ======================================================================================

#pragma once

#include "../../lib/commands/CommandErrors.h"
#include "../../Common.h"

// -------------------------------------------------------------------------------------------------
// PLUGIN CONFIGURATION

// Device identifier for MQTT topics - defaults to HOST_NAME if not overridden
// This allows multiple controllers to connect to the same MQTT broker with unique topics
// Override this if you need different MQTT topic names than your network hostname
#ifndef MQTT_DEVICE_ID
  #define MQTT_DEVICE_ID       HOST_NAME         //    HOST_NAME, Unique device identifier for MQTT topics.             Option
#endif

// Compile-time check that MQTT_DEVICE_ID is not an empty string
// HOST_NAME is always a string literal like "OCS" or ""
#if defined(MQTT_DEVICE_ID)
  static_assert(sizeof(MQTT_DEVICE_ID) > 1, "MQTT_DEVICE_ID cannot be empty - set HOST_NAME in Config.h");
#endif

#ifndef MQTT_BROKER_HOST
  #define MQTT_BROKER_HOST     "192.168.1.100"   //    "...", MQTT broker IP address (host names aren't looked up).     Option
#endif
#ifndef MQTT_BROKER_PORT
  #define MQTT_BROKER_PORT     1883              //    1883, MQTT broker port.                                          Option
#endif
#ifndef MQTT_CLIENT_ID
  #define MQTT_CLIENT_ID       MQTT_DEVICE_ID    //    MQTT_DEVICE_ID, MQTT client identifier.                          Option
#endif

#ifndef MQTT_USERNAME
  #define MQTT_USERNAME        "onstep"          //    "onstep", MQTT username for authentication (empty "" = none).    Option
#endif
#ifndef MQTT_PASSWORD
  #define MQTT_PASSWORD        "password"        //    "password", MQTT password for authentication (empty "" = none).  Option
#endif

// -------------------------------------------------------------------------------------------------

#include "MqttClient.h"

#define MQTT_TOPIC_COMMAND     MQTT_DEVICE_ID "/cmd"
#define MQTT_TOPIC_RESPONSE    MQTT_DEVICE_ID "/response"
#define MQTT_TOPIC_ECHO        MQTT_DEVICE_ID "/echo"
#define MQTT_TOPIC_STATUS      MQTT_DEVICE_ID "/status"

#define MQTT_CMD_LENGTH        80                // longest MQTT command payload, the same as a serial channel's buffer
#define MQTT_REPLY_LENGTH      80                // reply buffer, the same as a serial channel's
#define MQTT_MSG_BUFFER_SIZE   256               // one echo message
#define MQTT_IN_QUEUE          8                 // MQTT commands waiting to run
#define MQTT_OUT_QUEUE         16                // responses and echoes waiting to be published
#define MQTT_PUBLISH_PER_PASS  8

// Fixed-size ring buffer; everything runs in the main loop, so no locking is needed
template <typename T, int N> class MqttQueue {
  public:
    bool send(const T &item) {
      if (count >= N) return false;
      items[(head + count) % N] = item; count++;
      return true;
    }
    bool receive(T &item) {
      if (count == 0) return false;
      item = items[head]; head = (head + 1) % N; count--;
      return true;
    }
    T *peek() { return count == 0 ? NULL : &items[head]; }
    void drop() { if (count > 0) { head = (head + 1) % N; count--; } }
    void clear() { head = 0; count = 0; }
    int spaces() { return N - count; }
  private:
    T items[N];
    int head = 0;
    int count = 0;
};

typedef struct MqttInbound {
  char text[MQTT_CMD_LENGTH + 1];
} MqttInbound;

enum MqttOutboundKind : uint8_t {
  MQTT_OUT_RESPONSE,     // an MQTT command and its reply
  MQTT_OUT_ECHO_OTHER,   // a command from another channel
  MQTT_OUT_REJECTED,     // an MQTT message that can't be a command (reply holds the reason)
  MQTT_OUT_IGNORED       // a retained MQTT command, not run
};

typedef struct MqttOutbound {
  MqttOutboundKind kind;
  char command[MQTT_CMD_LENGTH + 3];
  char reply[MQTT_REPLY_LENGTH + 4];
} MqttOutbound;

class Mqtt {
  public:
    void init();
    bool command(char reply[], char command[], char parameter[], bool *supressFrame, bool *numericReply, CommandError *commandError);

    // network side: runs the MQTT client and publishes what's queued (priority 7 task)
    void networkPoll();
    // command side: runs one MQTT command per pass, like a serial channel (priority 5 task)
    void executePoll();

    // called by the MQTT client
    bool receive(const uint8_t *payload, uint16_t length, uint8_t flags);
    void connectionChanged(bool online);

  private:
    MqttClient client;

    bool initialized = false;
    unsigned long disconnectedSince = 0;
    bool everConnected = false;
    unsigned long droppedOutbound = 0;
    unsigned long reportedDropped = 0;
    char message[MQTT_MSG_BUFFER_SIZE];

    // command side state
    MqttInbound current;
    int currentPos = -1;
    const char *executingCommand = NULL;
    CommandError lastCommandError = CE_NONE;

    MqttQueue<MqttInbound, MQTT_IN_QUEUE> inQueue;
    MqttQueue<MqttOutbound, MQTT_OUT_QUEUE> outQueue;

    void publishPending();
    bool validateDeviceId(const char *deviceId);
    static bool parseIp(const char *text, uint8_t ip[4]);
};

extern Mqtt mqtt;
