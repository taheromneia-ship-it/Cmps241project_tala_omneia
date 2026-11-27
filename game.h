#ifndef GAME_H
#define GAME_H

#include "board.h"

typedef struct {
    int r1;
    int c1;
    int r2;
    int c2;
} Move;

typedef struct {
    Board board;
    char current_player;
    int score_a;
    int score_b;
} Game;

void game_init(Game *game);


const char *game_validate_move(const Game *game,
                               const Move *move);


int game_apply_move(Game *game, const Move *move);

int game_is_over(const Game *game);
void game_print_scores(const Game *game);
void game_print_result(const Game *game);

#endif
