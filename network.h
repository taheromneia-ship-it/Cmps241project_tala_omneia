#ifndef NETWORK_H
#define NETWORK_H

#include "game.h"

/* Network Sprint 3: server owns Player A; remote client is Player B. */
int network_server_run(Game *game, int port);
int network_client_run(const char *server_ip, int port, Game *local_game);

#endif
