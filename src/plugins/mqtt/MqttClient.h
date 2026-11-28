// ======================================================================================
// MQTT Plugin - a small MQTT 3.1.1 client that never waits
//
// poll() does one short pass: it moves the connection on one step if it needs to, sends what
// the network will take now, and reads what has already arrived. Nothing in it waits for the
// broker; every wait is a deadline checked on a later pass. Outgoing packets are built in a
// buffer and sent as the network accepts them; incoming packets are parsed a piece at a time.
//
// Supports what the plugin needs: clean session, a will, one subscription, QoS 0 publish out,
// QoS 0 and 1 in, keepalive.
// ======================================================================================
#pragma once

#include "MqttTransport.h"

#ifndef MQTT_CONNECT_TIMEOUT
  #define MQTT_CONNECT_TIMEOUT   5000   // ms, longest wait for the TCP connection to the broker
#endif
#ifndef MQTT_RESPONSE_TIMEOUT
  #define MQTT_RESPONSE_TIMEOUT  5000   // ms, longest wait for CONNACK, SUBACK or a ping response
#endif
#ifndef MQTT_WRITE_STALL
  #define MQTT_WRITE_STALL       5000   // ms, the connection is dropped if the broker takes nothing for this long
#endif
#ifndef MQTT_RECONNECT_DELAY
  #define MQTT_RECONNECT_DELAY   5000   // ms before the first retry, doubling after each failure
#endif
#ifndef MQTT_RECONNECT_DELAY_MAX
  #define MQTT_RECONNECT_DELAY_MAX 60000 // ms, longest wait between retries
#endif
#ifndef MQTT_KEEPALIVE
  #define MQTT_KEEPALIVE         60     // s
#endif

#define MQTT_TX_BUFFER           1024   // outgoing packets waiting for the network
#define MQTT_RX_BUFFER           512    // the most of one incoming packet that is kept
#define MQTT_READ_PER_PASS       1024   // bytes read in one pass at most
#define MQTT_MESSAGES_PER_PASS   4      // incoming messages handed on in one pass at most

#define MQTT_MSG_RETAINED        1      // the broker sent it from its retained store
#define MQTT_MSG_TRUNCATED       2      // longer than MQTT_RX_BUFFER: only the start is given

enum MqttClientState : uint8_t { MQTT_DOWN, MQTT_TCP, MQTT_CONNACK, MQTT_SUBACK, MQTT_ONLINE };

class MqttClient {
  public:
    // return false if the message can't be taken now: it's offered again on a later pass,
    // and nothing more is read from the broker until then
    typedef bool (*MessageHandler)(const uint8_t *payload, uint16_t length, uint8_t flags);
    // called when the client goes online (after subscribing) and when it goes offline
    typedef void (*StateHandler)(bool online);

    void configure(const uint8_t ip[4], uint16_t port, const char *clientId, const char *username, const char *password,
                   const char *statusTopic, const char *subscribeTopic, MessageHandler onMessage, StateHandler onState);

    // one pass; connectAllowed false holds off starting a new connection
    void poll(bool connectAllowed = true);

    inline bool online() { return state == MQTT_ONLINE; }
    inline MqttClientState getState() { return state; }

    // queues a QoS 0 publish; returns false, queuing nothing, if there isn't room for it now
    bool publish(const char *topic, const char *payload, bool retained = false);
    inline int txFree() { return MQTT_TX_BUFFER - (txEnd - txStart); }
    static int publishSize(const char *topic, int payloadLength);
    // sends what the network takes now of what's queued
    void flush();

    // counters, for the log and for tests
    unsigned long connectAttempts = 0;
    unsigned long connectFailures = 0;

  private:
    MqttTransport net;

    uint8_t brokerIp[4] = {0, 0, 0, 0};
    uint16_t brokerPort = 1883;
    const char *clientId = "";
    const char *username = "";
    const char *password = "";
    const char *statusTopic = "";
    const char *subscribeTopic = "";
    MessageHandler onMessage = NULL;
    StateHandler onState = NULL;

    MqttClientState state = MQTT_DOWN;
    unsigned long deadline = 0;
    unsigned long nextAttempt = 0;
    unsigned long retryDelay = MQTT_RECONNECT_DELAY;
    unsigned long lastOut = 0;
    unsigned long lastIn = 0;
    unsigned long lastTxProgress = 0;
    bool pingOutstanding = false;
    unsigned long pingSent = 0;
    uint16_t subscribeId = 1;

    // outgoing
    uint8_t txBuf[MQTT_TX_BUFFER];
    int txStart = 0;
    int txEnd = 0;

    // incoming: fixed header, then the body (or as much of it as fits)
    enum RxPhase : uint8_t { RX_TYPE, RX_LENGTH, RX_BODY, RX_READY };
    RxPhase rxPhase = RX_TYPE;
    uint8_t rxType = 0;
    uint32_t rxRemaining = 0;   // the packet's body length
    uint32_t rxRead = 0;        // body bytes read so far
    uint8_t rxLengthBytes = 0;
    uint32_t rxMultiplier = 1;
    uint8_t rxBuf[MQTT_RX_BUFFER];

    void startConnect();
    void fail(const char *reason);
    void readIncoming();
    bool handlePacket();      // false if the packet must be offered again later
    void goOnline();

    // packet building (callers check txFree() first)
    bool reserve(int n);
    void put(uint8_t b);
    void put16(uint16_t v);
    void putString(const char *s);
    void putLength(uint32_t length);
    static int lengthBytes(uint32_t length);
    void sendConnect();
    void sendSubscribe();
};
