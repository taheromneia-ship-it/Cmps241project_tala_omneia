#ifndef BOT_H
#define BOT_H

#include "game.h"

/* Selects a valid move for the bot. Returns 1 if a move was found. */
int bot_choose_move(const Game *game, Move *move);

#endif
