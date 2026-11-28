#ifndef MQTT_MODULE_H
#define MQTT_MODULE_H

#include "config.h"
#include "dimmer.h"

void mqtt_init();
void mqtt_tick();
void sendStateToHA();
void sendDiscoveryConfig();
void reconnect();
void callback(char* topic, byte* payload, unsigned int length);
void reboot_esp32();

#endif
