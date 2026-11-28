// ======================================================================================
// MQTT Plugin for OnStepX and OCS - Implementation
// ======================================================================================

#include "Mqtt.h"

#include "../../lib/tasks/OnTask.h"
#include "../../lib/commands/BufferCmds.h"

#if defined(WATCHDOG)
  #include "../../observatory/Observatory.h"
  #define MQTT_COMMAND_TARGET observatory
#else
  #include "../../telescope/Telescope.h"
  #if defined(MOUNT_PRESENT) && defined(MQTT_TRANSPORT_CONNECT_WAITS)
    #include "../../telescope/mount/Mount.h"
    #define MQTT_HOLD_CONNECT_WHILE_SLEWING
  #endif
  #define MQTT_COMMAND_TARGET telescope
#endif

Mqtt mqtt;

// command side only: parses MQTT payloads exactly as a serial channel parses its input
static Buffer mqttBuffer;

void mqttExecuteWrapper() { mqtt.executePoll(); }
void mqttNetworkWrapper() { mqtt.networkPoll(); }

static bool mqttMessage(const uint8_t *payload, uint16_t length, uint8_t flags) { return mqtt.receive(payload, length, flags); }
static void mqttState(bool online) { mqtt.connectionChanged(online); }

bool Mqtt::validateDeviceId(const char* deviceId) {
  if (!deviceId || deviceId[0] == '\0') {
    DLF("ERR: MQTT Plugin, MQTT_DEVICE_ID cannot be empty");
    return false;
  }

  // Validate characters: A-Z, a-z, 0-9, underscore, hyphen
  for (int i = 0; deviceId[i] != '\0' && i < 64; i++) {
    char c = deviceId[i];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-')) {
      DF("ERR: MQTT Plugin, MQTT_DEVICE_ID contains invalid character '");
      D(c);
      DF("' at position ");
      DL(i);
      DLF("ERR: MQTT Plugin, Only letters (A-Z, a-z), numbers (0-9), underscore (_), and hyphen (-) are allowed");
      return false;
    }
  }

  return true;
}

// "a.b.c.d" only: host names would need a DNS lookup, and those wait
bool Mqtt::parseIp(const char *text, uint8_t ip[4]) {
  int part = 0, value = -1;
  for (const char *p = text; ; p++) {
    if (*p >= '0' && *p <= '9') {
      value = (value < 0 ? 0 : value*10) + (*p - '0');
      if (value > 255) return false;
    } else
    if (*p == '.' || *p == 0) {
      if (value < 0 || part > 3) return false;
      ip[part++] = value;
      value = -1;
      if (*p == 0) break;
    } else return false;
  }
  return part == 4;
}

void Mqtt::init() {
  if (initialized) return;

  VLF("MSG: MQTT Plugin, initializing");

  if (!validateDeviceId(MQTT_DEVICE_ID)) {
    DLF("ERR: MQTT Plugin, initialization failed due to invalid MQTT_DEVICE_ID");
    DLF("ERR: MQTT Plugin, check HOST_NAME or override MQTT_DEVICE_ID in Mqtt.h");
    return;
  }

  uint8_t ip[4];
  if (!parseIp(MQTT_BROKER_HOST, ip)) {
    DF("ERR: MQTT Plugin, MQTT_BROKER_HOST must be an IP address such as \"192.168.1.100\", not "); DL(MQTT_BROKER_HOST);
    DLF("ERR: MQTT Plugin, initialization failed");
    return;
  }

  client.configure(ip, MQTT_BROKER_PORT, MQTT_CLIENT_ID, MQTT_USERNAME, MQTT_PASSWORD,
                   MQTT_TOPIC_STATUS, MQTT_TOPIC_COMMAND, mqttMessage, mqttState);

  VF("MSG: MQTT Plugin, device ID: "); VL(MQTT_DEVICE_ID);
  VF("MSG: MQTT Plugin, broker: "); V(MQTT_BROKER_HOST); V(":"); VL(MQTT_BROKER_PORT);
  VF("MSG: MQTT Plugin, client ID: "); VL(MQTT_CLIENT_ID);
  VF("MSG: MQTT Plugin, network: "); VL(MQTT_TRANSPORT_NAME);
  VF("MSG: MQTT Plugin, command topic: "); VL(MQTT_TOPIC_COMMAND);
  VF("MSG: MQTT Plugin, response topic: "); VL(MQTT_TOPIC_RESPONSE);

  VF("MSG: MQTT Plugin, start command task (rate 2ms priority 5)... ");
  if (tasks.add(2, 0, true, 5, mqttExecuteWrapper, "MQTTcmd")) { VLF("success"); } else { VLF("FAILED!"); return; }

  // the broker connection is made by the network task, so start-up never waits for it
  VF("MSG: MQTT Plugin, start network task (rate 10ms priority 7)... ");
  if (tasks.add(10, 0, true, 7, mqttNetworkWrapper, "MQTTnet")) { VLF("success"); } else { VLF("FAILED!"); return; }

  initialized = true;
}

// ---------------------------------------------------------------------------------------
// Network side

void Mqtt::networkPoll() {
  if (!initialized) return;

  bool connectAllowed = true;
  #ifdef MQTT_HOLD_CONNECT_WHILE_SLEWING
    // here a connection attempt can wait up to MQTT_ETHERNET_CONNECT_TIMEOUT, so not while slewing
    connectAllowed = !mount.isSlewing();
  #endif
  client.poll(connectAllowed);

  if (client.online()) {
    publishPending();
    client.flush();
  } else
  if (client.getState() <= MQTT_TCP) {
    // nothing can be published now, so don't let old messages pile up
    outQueue.clear();
  }
}

void Mqtt::connectionChanged(bool online) {
  if (online) {
    if (everConnected && disconnectedSince != 0) {
      snprintf(message, sizeof(message), "Connection restored after %lu seconds - commands and responses during this period were not published to MQTT", (millis() - disconnectedSince)/1000UL);
      client.publish(MQTT_TOPIC_ECHO, message);
    }
    everConnected = true;
    disconnectedSince = 0;
  } else {
    disconnectedSince = millis();
    if (disconnectedSince == 0) disconnectedSince = 1;
    outQueue.clear();
  }
}

// An incoming message on the command topic. Returns false if it can't be taken yet: the client
// then offers it again later and reads nothing more from the broker meanwhile.
bool Mqtt::receive(const uint8_t *payload, uint16_t length, uint8_t flags) {
  // an empty message is how a retained command is removed, not a command
  if (length == 0) return true;

  // ignore surrounding white space, such as the new line some tools add
  unsigned int start = 0, end = length;
  while (start < end && isspace(payload[start])) start++;
  while (end > start && isspace(payload[end - 1])) end--;
  if (start == end) return true;

  // accept a bare command too: add the ':' and '#' a serial client would send
  bool opened = payload[start] == ':' || payload[start] == ';';
  bool closed = payload[end - 1] == '#';
  unsigned int needed = (end - start) + (opened ? 0 : 1) + (closed ? 0 : 1);
  bool hasNul = memchr(payload + start, 0, end - start) != NULL;
  bool retained = flags & MQTT_MSG_RETAINED;

  if (retained || needed > MQTT_CMD_LENGTH || hasNul || (flags & MQTT_MSG_TRUNCATED)) {
    if (outQueue.spaces() < 1) return false;
    MqttOutbound out;
    out.kind = retained ? MQTT_OUT_IGNORED : MQTT_OUT_REJECTED;
    unsigned int n = end - start > 40 ? 40 : end - start;
    if (hasNul) strcpy(out.command, "(binary)"); else {
      memcpy(out.command, payload + start, n); out.command[n] = 0;
      if (end - start > 40 || (flags & MQTT_MSG_TRUNCATED)) strcat(out.command, "...");
    }
    strcpy(out.reply, retained ? "retained, not run" : hasNul ? "contains a NUL" : "too long");
    outQueue.send(out);
    if (retained) { VF("MSG: MQTT Plugin, ignored a retained command: "); VL(out.command); }
    return true;
  }

  if (inQueue.spaces() < 1) return false;

  MqttInbound in;
  unsigned int n = 0;
  if (!opened) in.text[n++] = ':';
  memcpy(in.text + n, payload + start, end - start); n += end - start;
  if (!closed) in.text[n++] = '#';
  in.text[n] = 0;
  inQueue.send(in);

  VF("MSG: MQTT Plugin, received: "); VL(in.text);
  return true;
}

void Mqtt::publishPending() {
  if (droppedOutbound != reportedDropped) {
    snprintf(message, sizeof(message), "WRN: %lu echoes or responses were not published (queue full)", droppedOutbound - reportedDropped);
    if (!client.publish(MQTT_TOPIC_ECHO, message)) return;
    reportedDropped = droppedOutbound;
  }

  for (int i = 0; i < MQTT_PUBLISH_PER_PASS; i++) {
    MqttOutbound *out = outQueue.peek();
    if (out == NULL) return;

    const char *response = NULL;
    switch (out->kind) {
      case MQTT_OUT_RESPONSE:
        snprintf(message, sizeof(message), "Received: %s, Response: %s, Source: MQTT", out->command, out->reply);
        response = out->reply;
      break;
      case MQTT_OUT_ECHO_OTHER:
        snprintf(message, sizeof(message), "Received: %s, Source: OTHER", out->command);
      break;
      case MQTT_OUT_REJECTED:
        snprintf(message, sizeof(message), "Rejected: %s, Response: 0, Source: MQTT (%s)", out->command, out->reply);
        response = "0";
      break;
      case MQTT_OUT_IGNORED:
        snprintf(message, sizeof(message), "Ignored: %s, Source: MQTT (%s)", out->command, out->reply);
      break;
    }

    // both parts go together or not at all, so the echo and response topics stay in step
    int needed = MqttClient::publishSize(MQTT_TOPIC_ECHO, strlen(message));
    if (response) needed += MqttClient::publishSize(MQTT_TOPIC_RESPONSE, strlen(response));
    if (client.txFree() < needed) return;

    client.publish(MQTT_TOPIC_ECHO, message);
    if (response) client.publish(MQTT_TOPIC_RESPONSE, response);
    outQueue.drop();
  }
}

// ---------------------------------------------------------------------------------------
// Command side: runs in the main loop at priority 5, as a serial command channel does

void Mqtt::executePoll() {
  if (!initialized) return;

  // one command per pass, and only when its response can be queued
  if (outQueue.spaces() < 1) return;

  if (currentPos < 0) {
    if (!inQueue.receive(current)) return;
    currentPos = 0;
    mqttBuffer.flush();
  }

  bool ready = false;
  while (current.text[currentPos] != 0 && !ready) ready = mqttBuffer.add(current.text[currentPos++]);
  if (current.text[currentPos] == 0) currentPos = -1;
  if (!ready) { mqttBuffer.flush(); return; }

  // the same steps as CommandProcessor::poll() and CommandProcessor::command()
  char *cmd = mqttBuffer.getCmd();
  char *parameter = mqttBuffer.getParameter();

  MqttOutbound out;
  out.kind = MQTT_OUT_RESPONSE;
  snprintf(out.command, sizeof(out.command), ":%s%s#", cmd, parameter);

  char reply[MQTT_REPLY_LENGTH] = "";
  bool numericReply = true;
  bool suppressFrame = false;
  CommandError commandError = CE_NONE;

  if (cmd[0] == (char)6 && cmd[1] == '0') {
    // the buffer's notice that the command's checksum failed
    strcpy(reply, "CK_FAIL");
    numericReply = false;
  } else
  if (cmd[0] == 'G' && cmd[1] == 'E' && parameter[0] == 0) {
    // :GE# get last command error numeric code, as a serial channel has its own
    snprintf(reply, sizeof(reply), "%02d", (int)lastCommandError);
    numericReply = false;
  } else {
    executingCommand = cmd;
    bool handled = MQTT_COMMAND_TARGET.command(reply, cmd, parameter, &suppressFrame, &numericReply, &commandError);
    executingCommand = NULL;
    if (!handled && commandError != CE_0 && commandError != CE_1) commandError = CE_CMD_UNKNOWN;
  }
  reply[MQTT_REPLY_LENGTH - 1] = 0;

  if (numericReply) {
    if (commandError != CE_NONE && commandError != CE_1) strcpy(reply, "0"); else strcpy(reply, "1");
    suppressFrame = true;
  }

  if (strlen(reply) > 0 || mqttBuffer.checksum) {
    if (mqttBuffer.checksum) {
      size_t len = strlen(reply);
      if (len > MQTT_REPLY_LENGTH - 5) { len = MQTT_REPLY_LENGTH - 5; reply[len] = 0; }
      uint8_t cks = 0;
      for (size_t i = 0; i < len; i++) cks += reply[i];
      snprintf(reply + len, 3, "%02X", cks);
      reply[len + 2] = mqttBuffer.getSeq()[0];
      reply[len + 3] = 0;
      suppressFrame = false;
    }
    if (!suppressFrame) {
      size_t len = strlen(reply);
      if (len > MQTT_REPLY_LENGTH - 2) len = MQTT_REPLY_LENGTH - 2;
      reply[len] = '#'; reply[len + 1] = 0;
    }
  }

  if (commandError != CE_NULL) lastCommandError = commandError;

  strncpy(out.reply, reply, sizeof(out.reply) - 1);
  out.reply[sizeof(out.reply) - 1] = 0;
  // a command that yields can let other channels fill the queue first, so this can still fail
  if (!outQueue.send(out)) droppedOutbound++;

  mqttBuffer.flush();
}

// Called for every command from every channel (PLUGIN command processing). Never blocks:
// commands from other channels are queued and published by the network side.
bool Mqtt::command(char reply[], char command[], char parameter[], bool *supressFrame, bool *numericReply, CommandError *commandError) {
  (void)reply; (void)supressFrame; (void)numericReply; (void)commandError;

  if (!initialized || !client.online()) return false;

  // our own command, published with its response
  if (command == executingCommand) return false;

  MqttOutbound out;
  out.kind = MQTT_OUT_ECHO_OTHER;
  snprintf(out.command, sizeof(out.command), ":%s%s#", command, parameter);
  out.reply[0] = 0;
  if (!outQueue.send(out)) droppedOutbound++;

  return false;
}
