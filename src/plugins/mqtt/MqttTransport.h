// ======================================================================================
// MQTT Plugin - network transports that never wait
//
// One small adapter per network library, chosen from OPERATIONAL_MODE. Each gives:
//   startConnect(ip, port)  begin a TCP connection; returns false if it can't be started
//   pollConnect()           MQTT_TCP_PENDING, MQTT_TCP_UP or MQTT_TCP_FAILED
//   writeSome(buf, n)       sends what fits now (0..n bytes) and returns the count
//   bytesAvailable(), readSome()  what has arrived, never waiting for more
//   isConnected(), stop(), linkUp()
// The client keeps any part of a packet that didn't fit and sends it on a later pass.
//
//  ESP32 WiFi          lwIP BSD sockets used directly (non-blocking connect, MSG_DONTWAIT):
//                      no waits at all.
//  W5100/W5500         Arduino Ethernet 2.0 / EthernetX: connect waits until connected or
//                      MQTT_ETHERNET_CONNECT_TIMEOUT (15 ms) - only when the broker host
//                      doesn't answer. Writes are limited to availableForWrite(), so the
//                      library's send loop never has to wait. stop() waits up to the same 15 ms,
//                      then closes the socket without waiting for the broker.
//  Teensy 4.1 native   NativeEthernet: connectPoll(true) makes connect non-blocking; writes are
//                      limited to availableForWrite() (its send loop has no timeout at all).
// ======================================================================================
#pragma once

#include "../../Common.h"

// MQTT_ETHERNET_CONNECT_TIMEOUT is set in Mqtt.h

enum MqttTcpState : uint8_t { MQTT_TCP_PENDING, MQTT_TCP_UP, MQTT_TCP_FAILED };

#if OPERATIONAL_MODE == WIFI && defined(ESP32)
  // -------------------------------------------------------------------------------------
  // ESP32 WiFi: lwIP sockets
  #include "../../lib/wifi/WifiManager.h"
  #include <WiFi.h>
  #include <lwip/sockets.h>
  #include <errno.h>
  #define MQTT_TRANSPORT_NAME "lwIP sockets"

  class MqttTransport {
    public:
      bool linkUp() { return wifiManager.active && WiFi.status() == WL_CONNECTED; }

      bool startConnect(const uint8_t ip[4], uint16_t port) {
        stop();
        fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        int flags = lwip_fcntl(fd, F_GETFL, 0);
        lwip_fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int one = 1;
        lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        memcpy(&addr.sin_addr.s_addr, ip, 4);
        int r = lwip_connect(fd, (struct sockaddr *)&addr, sizeof(addr));
        if (r == 0) { state = MQTT_TCP_UP; return true; }
        if (errno == EINPROGRESS) { state = MQTT_TCP_PENDING; return true; }
        stop();
        return false;
      }

      MqttTcpState pollConnect() {
        if (fd < 0) return MQTT_TCP_FAILED;
        if (state != MQTT_TCP_PENDING) return state;
        fd_set w; FD_ZERO(&w); FD_SET(fd, &w);
        struct timeval tv = {0, 0};
        int r = lwip_select(fd + 1, NULL, &w, NULL, &tv);
        if (r < 0) { state = MQTT_TCP_FAILED; return state; }
        if (r == 0) return MQTT_TCP_PENDING;
        int err = 0; socklen_t len = sizeof(err);
        if (lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) state = MQTT_TCP_FAILED; else state = MQTT_TCP_UP;
        return state;
      }

      int writeSome(const uint8_t *buf, int n) {
        if (fd < 0 || state != MQTT_TCP_UP || n <= 0) return 0;
        int r = lwip_send(fd, buf, n, MSG_DONTWAIT);
        if (r >= 0) return r;
        if (errno != EAGAIN && errno != EWOULDBLOCK) broken = true;
        return 0;
      }

      int bytesAvailable() {
        if (fd < 0 || state != MQTT_TCP_UP) return 0;
        int count = 0;
        if (lwip_ioctl(fd, FIONREAD, &count) < 0) { broken = true; return 0; }
        return count;
      }

      int readSome(uint8_t *buf, int n) {
        if (fd < 0 || state != MQTT_TCP_UP || n <= 0) return 0;
        int r = lwip_recv(fd, buf, n, MSG_DONTWAIT);
        if (r > 0) return r;
        if (r == 0) broken = true;   // the broker closed the connection
        else if (errno != EAGAIN && errno != EWOULDBLOCK) broken = true;
        return 0;
      }

      // FIONREAD can't see an orderly close, so peek for it when nothing is waiting
      bool isConnected() {
        if (fd < 0 || state != MQTT_TCP_UP || broken) return false;
        uint8_t b;
        int r = lwip_recv(fd, &b, 1, MSG_DONTWAIT | MSG_PEEK);
        if (r == 0) broken = true;
        else if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) broken = true;
        return !broken;
      }

      void stop() {
        if (fd >= 0) lwip_close(fd);
        fd = -1; state = MQTT_TCP_FAILED; broken = false;
      }

    private:
      int fd = -1;
      MqttTcpState state = MQTT_TCP_FAILED;
      bool broken = false;
  };

#elif OPERATIONAL_MODE == ETHERNET_W5100 || OPERATIONAL_MODE == ETHERNET_W5500
  // -------------------------------------------------------------------------------------
  // W5100/W5500: Arduino Ethernet 2.0 or EthernetX
  #include "../../lib/ethernet/EthernetManager.h"
  #include <Ethernet.h>
  #define MQTT_TRANSPORT_NAME "W5x00 Ethernet"
  #define MQTT_TRANSPORT_CONNECT_WAITS      // connect and stop can wait up to MQTT_ETHERNET_CONNECT_TIMEOUT

  class MqttTransport {
    public:
      // a W5100 can't report the link, so only a known-down link counts as down
      bool linkUp() { return ethernetManager.active && Ethernet.linkStatus() != LinkOFF; }
      bool startConnect(const uint8_t ip[4], uint16_t port) {
        client.stop();
        client.setConnectionTimeout(MQTT_ETHERNET_CONNECT_TIMEOUT);
        up = client.connect(IPAddress(ip[0], ip[1], ip[2], ip[3]), port);
        return true;
      }
      MqttTcpState pollConnect() { return up ? MQTT_TCP_UP : MQTT_TCP_FAILED; }
      int writeSome(const uint8_t *buf, int n) {
        int room = client.availableForWrite();
        if (room <= 0 || n <= 0) return 0;
        return (int)client.write(buf, n < room ? n : room);
      }
      int bytesAvailable() { return client.available(); }
      int readSome(uint8_t *buf, int n) { return n > 0 && client.available() > 0 ? client.read(buf, n) : 0; }
      bool isConnected() { return up && client.connected(); }
      void stop() { if (up) client.stop(); up = false; }
    private:
      EthernetClient client;
      bool up = false;
  };

#elif OPERATIONAL_MODE == ETHERNET_TEENSY41
  // -------------------------------------------------------------------------------------
  // Teensy 4.1 built-in Ethernet: NativeEthernet
  #include "../../lib/ethernet/EthernetManager.h"
  #include <NativeEthernet.h>
  #define MQTT_TRANSPORT_NAME "Teensy 4.1 NativeEthernet"

  class MqttTransport {
    public:
      bool linkUp() { return ethernetManager.active && Ethernet.linkStatus() == LinkON; }
      bool startConnect(const uint8_t ip[4], uint16_t port) {
        stop();
        client.setConnectionTimeout(200);   // connect doesn't wait here (connectPoll), so not MQTT_ETHERNET_CONNECT_TIMEOUT
        client.connectPoll(true);   // connect() returns at once; connectPoll() reports when it's up
        if (!client.connect(IPAddress(ip[0], ip[1], ip[2], ip[3]), port)) return false;
        started = true; up = false;
        return true;
      }
      MqttTcpState pollConnect() {
        if (!started) return MQTT_TCP_FAILED;
        if (!up) {
          if (client.connectPoll()) up = true; else
          if (client.status() == 0) {
            // refused: connectPoll() has freed the socket but the client still holds its index,
            // which another client may be given next; forget it so it's never touched again
            stop();
            return MQTT_TCP_FAILED;
          }
        }
        return up ? MQTT_TCP_UP : MQTT_TCP_PENDING;
      }
      int writeSome(const uint8_t *buf, int n) {
        if (!up || n <= 0) return 0;
        int room = client.availableForWrite();   // NativeEthernet's send spins forever without this check
        if (room <= 0) return 0;
        return (int)client.write(buf, n < room ? n : room);
      }
      int bytesAvailable() { return up ? client.available() : 0; }
      int readSome(uint8_t *buf, int n) { return up && n > 0 && client.available() > 0 ? client.read(buf, n) : 0; }
      bool isConnected() { return up && client.connected(); }
      // stop() does nothing if the socket is already freed, so also start again with a new client
      void stop() { if (started) { client.stop(); client = EthernetClient(); } started = false; up = false; }
    private:
      EthernetClient client;
      bool started = false;
      bool up = false;
  };

#else
  #error "MQTT Plugin: needs ESP32 WiFi, W5100/W5500 Ethernet or Teensy 4.1 Ethernet"
#endif
