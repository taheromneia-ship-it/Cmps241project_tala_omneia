#include "bot.h"


static int box_sides(const Board *board, int r, int c)
{
    return board->horizontal[r][c] +
           board->horizontal[r + 1][c] +
           board->vertical[r][c] +
           board->vertical[r][c + 1];
}

static int evaluate_move(const Game *game, const Move *m)
{
    const Board *b = &game->board; //pointer to the original game board
    int r, c; //coordinates of the edge
    int captures = 0; //nb of boxes the move completes
    int danger = 0; //nb of adjacent boxes having three sides after the move
    int newly_three_sided = 0; //nb of adjacent boxes that newly become three-sided because of the move (=danger)

    
    if (m->r1 == m->r2) {            //two endpoints having the same row -> horizontal edge
        r = m->r1;
        c = (m->c1 < m->c2) ? m->c1 : m->c2; //horizontal edges are represented using their left endpoint (which is why we use the smallest column index)

        if (r > 0 && box_sides(b, r - 1, c) == 3)
            captures++;
        if (r < BOX_ROWS && box_sides(b, r, c) == 3)
            captures++;
    } else {                             /* vertical edge */
        r = (m->r1 < m->r2) ? m->r1 : m->r2;
        c = m->c1;

        if (c > 0 && box_sides(b, r, c - 1) == 3)
            captures++;
        if (c < BOX_COLS && box_sides(b, r, c) == 3)
            captures++;
    }

   
    Board copy = *b;
    if (m->r1 == m->r2)
        copy.horizontal[r][c] = 1;
    else
        copy.vertical[r][c] = 1;

    if (m->r1 == m->r2) {
        if (r > 0) {
            int before = box_sides(b, r - 1, c);
            int after = box_sides(&copy, r - 1, c);
            if (after == 3) danger++;
            if (before != 3 && after == 3) newly_three_sided++;
        }
        if (r < BOX_ROWS) {
            int before = box_sides(b, r, c);
            int after = box_sides(&copy, r, c);
            if (after == 3) danger++;
            if (before != 3 && after == 3) newly_three_sided++;
        }
    } else {
        if (c > 0) {
            int before = box_sides(b, r, c - 1);
            int after = box_sides(&copy, r, c - 1);
            if (after == 3) danger++;
            if (before != 3 && after == 3) newly_three_sided++;
        }
        if (c < BOX_COLS) {
            int before = box_sides(b, r, c);
            int after = box_sides(&copy, r, c);
            if (after == 3) danger++;
            if (before != 3 && after == 3) newly_three_sided++;
        }
    }

    
    return captures * 1000 - newly_three_sided * 100 - danger * 10;
}

int bot_choose_move(const Game *game, Move *move)
{
    int best_score = -1000000;
    int found = 0;

    
    for (int r = 0; r <= BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            Move candidate = {r, c, r, c + 1};
            if (game_validate_move(game, &candidate) == 0) {
                int score = evaluate_move(game, &candidate);
                if (!found || score > best_score) {
                    best_score = score;
                    *move = candidate;
                    found = 1;
                }
            }
        }
    }

    
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c <= BOX_COLS; c++) {
            Move candidate = {r, c, r + 1, c};
            if (game_validate_move(game, &candidate) == 0) {
                int score = evaluate_move(game, &candidate);
                if (!found || score > best_score) {
                    best_score = score;
                    *move = candidate;
                    found = 1;
                }
            }
        }
    }

    return found;
}
