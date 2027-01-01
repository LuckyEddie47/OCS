// -----------------------------------------------------------------------------------
// MQTT Plugin - validate the settings in Mqtt.h
#pragma once

// Numbers
#if MQTT_BROKER_PORT < 1 || MQTT_BROKER_PORT > 65535
  #error "Configuration (Mqtt.h): MQTT_BROKER_PORT must be a number between 1 and 65535."
#endif

#if MQTT_RECONNECT_DELAY < 100 || MQTT_RECONNECT_DELAY > 60000
  #error "Configuration (Mqtt.h): MQTT_RECONNECT_DELAY must be a number between 100 and 60000 (milliseconds.)"
#endif

#if MQTT_RECONNECT_DELAY_MAX < MQTT_RECONNECT_DELAY || MQTT_RECONNECT_DELAY_MAX > 3600000
  #error "Configuration (Mqtt.h): MQTT_RECONNECT_DELAY_MAX must be a number between MQTT_RECONNECT_DELAY and 3600000 (milliseconds.)"
#endif

#if MQTT_CONNECT_TIMEOUT < 100 || MQTT_CONNECT_TIMEOUT > 60000
  #error "Configuration (Mqtt.h): MQTT_CONNECT_TIMEOUT must be a number between 100 and 60000 (milliseconds.)"
#endif

#if MQTT_RESPONSE_TIMEOUT < 100 || MQTT_RESPONSE_TIMEOUT > 60000
  #error "Configuration (Mqtt.h): MQTT_RESPONSE_TIMEOUT must be a number between 100 and 60000 (milliseconds.)"
#endif

#if MQTT_WRITE_STALL < 100 || MQTT_WRITE_STALL > 60000
  #error "Configuration (Mqtt.h): MQTT_WRITE_STALL must be a number between 100 and 60000 (milliseconds.)"
#endif

#if MQTT_KEEPALIVE < 1 || MQTT_KEEPALIVE > 65535
  #error "Configuration (Mqtt.h): MQTT_KEEPALIVE must be a number between 1 and 65535 (seconds.)"
#endif

#if MQTT_ETHERNET_CONNECT_TIMEOUT < 1 || MQTT_ETHERNET_CONNECT_TIMEOUT > 1000
  #error "Configuration (Mqtt.h): MQTT_ETHERNET_CONNECT_TIMEOUT must be a number between 1 and 1000 (milliseconds.)"
#endif

// Strings, checked by the compiler
namespace MqttValidate {
  // "a.b.c.d", each part 0..255
  constexpr bool isIp(const char *s, int part = 0, int value = 0, int digits = 0) {
    return (*s >= '0' && *s <= '9') ? (digits < 3 && value*10 + (*s - '0') <= 255 && isIp(s + 1, part, value*10 + (*s - '0'), digits + 1)) :
           (*s == '.')              ? (digits > 0 && part < 3 && isIp(s + 1, part + 1, 0, 0)) :
           (*s == 0)                ? (digits > 0 && part == 3) :
           false;
  }
  constexpr bool isIdChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
  }
  // letters, numbers, _ and - only
  constexpr bool isId(const char *s) {
    return *s == 0 ? true : (isIdChar(*s) && isId(s + 1));
  }
}

static_assert(MqttValidate::isIp(MQTT_BROKER_HOST),
  "Configuration (Mqtt.h): MQTT_BROKER_HOST must be an IP address such as \"192.168.1.100\" (host names aren't looked up.)");
static_assert(sizeof(MQTT_DEVICE_ID) > 1,
  "Configuration (Mqtt.h): MQTT_DEVICE_ID can't be empty, set HOST_NAME in Config.h or MQTT_DEVICE_ID in Mqtt.h.");
static_assert(MqttValidate::isId(MQTT_DEVICE_ID),
  "Configuration (Mqtt.h): MQTT_DEVICE_ID may contain only letters, numbers, _ and -.");
static_assert(sizeof(MQTT_CLIENT_ID) > 1,
  "Configuration (Mqtt.h): MQTT_CLIENT_ID can't be empty.");
static_assert(sizeof(MQTT_USERNAME) >= 1 && sizeof(MQTT_PASSWORD) >= 1,
  "Configuration (Mqtt.h): MQTT_USERNAME and MQTT_PASSWORD must be strings, \"\" for none.");
