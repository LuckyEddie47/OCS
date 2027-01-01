// ======================================================================================
// MQTT Plugin - a small MQTT 3.1.1 client that never waits
// ======================================================================================

#include "Mqtt.h"   // the settings, then MqttClient.h

#define MQTT_CONNECT_PACKET   0x10
#define MQTT_CONNACK_PACKET   0x20
#define MQTT_PUBLISH_PACKET   0x30
#define MQTT_PUBACK_PACKET    0x40
#define MQTT_SUBSCRIBE_PACKET 0x82   // SUBSCRIBE has the fixed flags 0010
#define MQTT_SUBACK_PACKET    0x90
#define MQTT_PINGREQ_PACKET   0xC0
#define MQTT_PINGRESP_PACKET  0xD0

void MqttClient::configure(const uint8_t ip[4], uint16_t port, const char *clientId, const char *username, const char *password,
                           const char *statusTopic, const char *subscribeTopic, MessageHandler onMessage, StateHandler onState) {
  memcpy(brokerIp, ip, 4);
  brokerPort = port;
  this->clientId = clientId;
  this->username = username;
  this->password = password;
  this->statusTopic = statusTopic;
  this->subscribeTopic = subscribeTopic;
  this->onMessage = onMessage;
  this->onState = onState;
  nextAttempt = millis();
}

void MqttClient::poll(bool connectAllowed) {
  unsigned long now = millis();

  if (state == MQTT_DOWN) {
    if (!connectAllowed || !net.linkUp() || (long)(now - nextAttempt) < 0) return;
    startConnect();
    return;
  }

  if (!net.linkUp()) { fail("network down"); return; }

  if (state == MQTT_TCP) {
    MqttTcpState tcp = net.pollConnect();
    if (tcp == MQTT_TCP_FAILED) { fail("TCP connection refused or failed"); return; }
    if (tcp == MQTT_TCP_PENDING) {
      if ((long)(now - deadline) >= 0) fail("TCP connection timed out");
      return;
    }
    // TCP is up: start the MQTT session
    txStart = txEnd = 0;
    rxPhase = RX_TYPE;
    pingOutstanding = false;
    lastIn = lastOut = now;
    state = MQTT_CONNACK;
    sendConnect();
    if (state == MQTT_DOWN) return;
    deadline = now + MQTT_RESPONSE_TIMEOUT;
  }

  flush();
  if (state == MQTT_DOWN) return;

  readIncoming();
  if (state == MQTT_DOWN) return;

  if (!net.isConnected()) { fail("connection closed"); return; }

  now = millis();
  if (state == MQTT_CONNACK || state == MQTT_SUBACK) {
    if ((long)(now - deadline) >= 0) fail(state == MQTT_CONNACK ? "no CONNACK from the broker" : "no SUBACK from the broker");
    return;
  }

  // keepalive: ping when nothing has gone either way for the keepalive period
  if (pingOutstanding) {
    if ((long)(now - pingSent) >= MQTT_RESPONSE_TIMEOUT) { fail("no ping response from the broker"); return; }
  } else
  if ((now - lastOut) >= MQTT_KEEPALIVE*1000UL || (now - lastIn) >= MQTT_KEEPALIVE*1000UL) {
    if (reserve(2)) {
      put(MQTT_PINGREQ_PACKET); put(0);
      pingOutstanding = true;
      pingSent = now;
      flush();
    }
  }
}

void MqttClient::startConnect() {
  connectAttempts++;
  VF("MSG: MQTT Plugin, connecting to broker ("); V(MQTT_TRANSPORT_NAME); VLF(")");
  if (!net.startConnect(brokerIp, brokerPort)) { state = MQTT_TCP; fail("TCP connection couldn't be started"); return; }
  state = MQTT_TCP;
  deadline = millis() + MQTT_CONNECT_TIMEOUT;
}

void MqttClient::fail(const char *reason) {
  (void)reason;   // only used by the debug log
  bool wasOnline = state == MQTT_ONLINE;
  VF("WRN: MQTT Plugin, "); V(wasOnline ? "connection lost: " : "connection failed: "); VL(reason);
  net.stop();
  state = MQTT_DOWN;
  txStart = txEnd = 0;
  rxPhase = RX_TYPE;
  pingOutstanding = false;
  unsigned long now = millis();
  if (wasOnline) {
    // a working connection that dropped: try again straight away
    retryDelay = MQTT_RECONNECT_DELAY;
    nextAttempt = now;
    if (onState) onState(false);
  } else {
    connectFailures++;
    nextAttempt = now + retryDelay;
    retryDelay = retryDelay*2 > MQTT_RECONNECT_DELAY_MAX ? MQTT_RECONNECT_DELAY_MAX : retryDelay*2;
  }
}

void MqttClient::goOnline() {
  // the status topic says "offline" (the will) until this replaces it
  publish(statusTopic, "online", true);
  state = MQTT_ONLINE;
  retryDelay = MQTT_RECONNECT_DELAY;
  VF("MSG: MQTT Plugin, connected, subscribed to "); VL(subscribeTopic);
  if (onState) onState(true);
}

// ---------------------------------------------------------------------------------------
// Sending: only what the network takes now

void MqttClient::flush() {
  if (txEnd == txStart) return;
  unsigned long now = millis();
  int n = net.writeSome(txBuf + txStart, txEnd - txStart);
  if (n > 0) {
    txStart += n;
    if (txStart == txEnd) txStart = txEnd = 0;
    lastTxProgress = now;
    lastOut = now;
  } else
  if ((long)(now - lastTxProgress) >= MQTT_WRITE_STALL) fail("the broker isn't reading (write stalled)");
}

bool MqttClient::reserve(int n) {
  if (txFree() < n) return false;
  if (txEnd == txStart) { txStart = txEnd = 0; lastTxProgress = millis(); }
  if (txEnd + n > MQTT_TX_BUFFER) {
    memmove(txBuf, txBuf + txStart, txEnd - txStart);
    txEnd -= txStart;
    txStart = 0;
  }
  return true;
}

void MqttClient::put(uint8_t b) { txBuf[txEnd++] = b; }
void MqttClient::put16(uint16_t v) { put(v >> 8); put(v & 0xFF); }
void MqttClient::putString(const char *s) {
  uint16_t n = strlen(s);
  put16(n);
  memcpy(txBuf + txEnd, s, n);
  txEnd += n;
}
void MqttClient::putLength(uint32_t length) {
  do {
    uint8_t b = length % 128;
    length /= 128;
    if (length > 0) b |= 0x80;
    put(b);
  } while (length > 0);
}
int MqttClient::lengthBytes(uint32_t length) { return length < 128 ? 1 : length < 16384 ? 2 : length < 2097152 ? 3 : 4; }

int MqttClient::publishSize(const char *topic, int payloadLength) {
  uint32_t remaining = 2 + strlen(topic) + payloadLength;
  return 1 + lengthBytes(remaining) + remaining;
}

bool MqttClient::publish(const char *topic, const char *payload, bool retained) {
  if (state != MQTT_ONLINE && state != MQTT_SUBACK) return false;
  int payloadLength = strlen(payload);
  if (!reserve(publishSize(topic, payloadLength))) return false;
  put(MQTT_PUBLISH_PACKET | (retained ? 1 : 0));
  putLength(2 + strlen(topic) + payloadLength);
  putString(topic);
  memcpy(txBuf + txEnd, payload, payloadLength);
  txEnd += payloadLength;
  return true;
}

void MqttClient::sendConnect() {
  bool login = strlen(username) > 0 && strlen(password) > 0;
  uint32_t remaining = 10 + 2 + strlen(clientId) + 2 + strlen(statusTopic) + 2 + 7;
  if (login) remaining += 2 + strlen(username) + 2 + strlen(password);
  // the buffer is empty here; a CONNECT that can't fit means the names are far too long
  if (!reserve(1 + lengthBytes(remaining) + remaining)) { fail("client ID, topic or login too long"); return; }
  put(MQTT_CONNECT_PACKET);
  putLength(remaining);
  putString("MQTT");
  put(4);                                      // protocol level 3.1.1
  // clean session, will (QoS 1, retained), and the login if there is one
  uint8_t flags = 0x02 | 0x04 | (1 << 3) | 0x20;
  if (login) flags |= 0x80 | 0x40;
  put(flags);
  put16(MQTT_KEEPALIVE);
  putString(clientId);
  putString(statusTopic);
  putString("offline");
  if (login) { putString(username); putString(password); }
}

void MqttClient::sendSubscribe() {
  uint32_t remaining = 2 + 2 + strlen(subscribeTopic) + 1;
  if (!reserve(1 + lengthBytes(remaining) + remaining)) { fail("subscribe topic too long"); return; }
  subscribeId++;
  if (subscribeId == 0) subscribeId = 1;
  put(MQTT_SUBSCRIBE_PACKET);
  putLength(remaining);
  put16(subscribeId);
  putString(subscribeTopic);
  put(1);                                      // QoS 1
}

// ---------------------------------------------------------------------------------------
// Receiving: only what has already arrived, a piece at a time

void MqttClient::readIncoming() {
  int budget = MQTT_READ_PER_PASS;
  int messages = 0;

  while (state != MQTT_DOWN) {
    if (rxPhase == RX_READY) {
      bool isMessage = (rxType & 0xF0) == MQTT_PUBLISH_PACKET;
      if (isMessage && messages >= MQTT_MESSAGES_PER_PASS) return;
      if (!handlePacket()) return;               // held: offered again next pass
      if (isMessage) messages++;
      rxPhase = RX_TYPE;
      continue;
    }
    if (budget <= 0) return;

    if (rxPhase == RX_TYPE || rxPhase == RX_LENGTH) {
      uint8_t b;
      if (net.readSome(&b, 1) != 1) return;
      budget--;
      lastIn = millis();
      if (rxPhase == RX_TYPE) {
        rxType = b;
        rxRemaining = 0; rxRead = 0; rxLengthBytes = 0; rxMultiplier = 1;
        rxPhase = RX_LENGTH;
      } else {
        rxRemaining += (uint32_t)(b & 0x7F)*rxMultiplier;
        rxMultiplier *= 128;
        if (++rxLengthBytes > 4) { fail("malformed packet from the broker"); return; }
        if ((b & 0x80) == 0) rxPhase = rxRemaining == 0 ? RX_READY : RX_BODY;
      }
      continue;
    }

    // RX_BODY: keep up to MQTT_RX_BUFFER bytes, discard the rest
    uint32_t left = rxRemaining - rxRead;
    int chunk = left > (uint32_t)budget ? budget : (int)left;
    int got;
    if (rxRead < MQTT_RX_BUFFER) {
      if ((uint32_t)chunk > MQTT_RX_BUFFER - rxRead) chunk = MQTT_RX_BUFFER - rxRead;
      got = net.readSome(rxBuf + rxRead, chunk);
    } else {
      uint8_t discard[64];
      if (chunk > (int)sizeof(discard)) chunk = sizeof(discard);
      got = net.readSome(discard, chunk);
    }
    if (got <= 0) return;
    budget -= got;
    rxRead += got;
    lastIn = millis();
    if (rxRead == rxRemaining) rxPhase = RX_READY;
  }
}

bool MqttClient::handlePacket() {
  uint32_t kept = rxRead < MQTT_RX_BUFFER ? rxRead : MQTT_RX_BUFFER;

  switch (rxType & 0xF0) {
    case MQTT_CONNACK_PACKET:
      if (state != MQTT_CONNACK || kept < 2) { fail("unexpected CONNACK"); return true; }
      if (rxBuf[1] != 0) {
        static const char *reasons[] = {"", "protocol version refused", "client ID refused", "broker unavailable", "bad username or password", "not authorized"};
        fail(rxBuf[1] <= 5 ? reasons[rxBuf[1]] : "connection refused by the broker");
        return true;
      }
      sendSubscribe();
      if (state == MQTT_DOWN) return true;
      state = MQTT_SUBACK;
      deadline = millis() + MQTT_RESPONSE_TIMEOUT;
      flush();
    return true;

    case MQTT_SUBACK_PACKET:
      if (state != MQTT_SUBACK || kept < 3) { fail("unexpected SUBACK"); return true; }
      if (((uint16_t)rxBuf[0] << 8 | rxBuf[1]) != subscribeId) return true;
      if (rxBuf[2] == 0x80) { fail("subscription refused by the broker"); return true; }
      goOnline();
      flush();
    return true;

    case MQTT_PINGRESP_PACKET:
      pingOutstanding = false;
    return true;

    case MQTT_PUBLISH_PACKET: {
      if (state != MQTT_SUBACK && state != MQTT_ONLINE) { fail("unexpected PUBLISH"); return true; }
      uint8_t qos = (rxType >> 1) & 3;
      if (qos > 1) { fail("PUBLISH with QoS 2, not subscribed for"); return true; }
      if (kept < 2) { fail("malformed PUBLISH"); return true; }
      uint32_t pos = 2 + ((uint32_t)rxBuf[0] << 8 | rxBuf[1]);
      uint16_t packetId = 0;
      if (qos == 1) {
        if (pos + 2 > kept) { fail("malformed PUBLISH"); return true; }
        packetId = (uint16_t)rxBuf[pos] << 8 | rxBuf[pos + 1];
        pos += 2;
      }
      if (pos > kept) { fail("malformed PUBLISH"); return true; }

      // a QoS 1 message needs room for its PUBACK before it's taken
      if (qos == 1 && txFree() < 4) return false;
      uint8_t flags = ((rxType & 1) ? MQTT_MSG_RETAINED : 0) | (rxRead > MQTT_RX_BUFFER ? MQTT_MSG_TRUNCATED : 0);
      if (onMessage && !onMessage(rxBuf + pos, kept - pos, flags)) return false;
      if (qos == 1) {
        reserve(4);
        put(MQTT_PUBACK_PACKET); put(2); put16(packetId);
      }
    }
    return true;

    default:
      // nothing else is expected from the broker with QoS 0 out and QoS 1 in: ignore it
    return true;
  }
}
