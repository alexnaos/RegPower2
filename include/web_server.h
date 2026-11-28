#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include "config.h"
#include "dimmer.h"
#include "mqtt_module.h"
#include "display_module.h"

void web_server_init();
void web_server_tick();

#endif
