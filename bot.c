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
    
    if (m->r1 == m->r2) {            //two endpoints having the same row -> horizontal edge
        r = m->r1;
        c = (m->c1 < m->c2) ? m->c1 : m->c2; //horizontal edges are indexed using their left endpoint (which is why we use the smallest column index)

        if (r > 0 && box_sides(b, r - 1, c) == 3) //(for a horizontal move)
            captures++;
        if (r < BOX_ROWS && box_sides(b, r, c) == 3)
            captures++;
    } else {                             //vertical edge
        r = (m->r1 < m->r2) ? m->r1 : m->r2; //smallest row nb cz vertical edges are indexed using their upper endpoint
        c = m->c1;

        if (c > 0 && box_sides(b, r, c - 1) == 3) //vertical move
            captures++;
        if (c < BOX_COLS && box_sides(b, r, c) == 3)
            captures++;
    } //a single move can capture 0, 1 or 2 boxes

   
    Board copy = *b; //creates a separate copy of the original board; 
                    //the bot draws the proposed edge on the copy not original board. 
                    //Otherwise, the bot would modify the game every time it evaluates a possible move.
    if (m->r1 == m->r2)
        copy.horizontal[r][c] = 1;
    else
        copy.vertical[r][c] = 1;

    if (m->r1 == m->r2) {
        if (r > 0) { //check the box above (r>0 cz the box on the first row does not have any box above it)
            int before = box_sides(b, r - 1, c);
            int after = box_sides(&copy, r - 1, c);
            if (after == 3) danger++;
            
        }
        if (r < BOX_ROWS) { //check the box below
            int before = box_sides(b, r, c);
            int after = box_sides(&copy, r, c);
            if (after == 3) danger++;
            
        }
    } else {
        if (c > 0) { //check left-sided box
            int before = box_sides(b, r, c - 1);
            int after = box_sides(&copy, r, c - 1);
            if (after == 3) danger++;
            
        }
        if (c < BOX_COLS) { //check right-sided box
            int before = box_sides(b, r, c);
            int after = box_sides(&copy, r, c);
            if (after == 3) danger++;
            
        }
    }

    
    return captures * 1000 - danger * 110; //manually-made formula that ensures the bot gets rewarded for capturing boxes more than getting penalized for dangerous moves (subject to change)
}

int bot_choose_move(const Game *game, Move *move)
{
    int best_score = -1000000; //very small nb so that any valid move can outperform it
    int found = 0; //indicates whether a valid move has been found

    //testing every possible horizontal move
    for (int r = 0; r <= BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            Move candidate = {r, c, r, c + 1};
            if (game_validate_move(game, &candidate) == 0) { //0=success in this fct
                int score = evaluate_move(game, &candidate);
                if (!found || score > best_score) {
                    best_score = score;
                    *move = candidate;
                    found = 1;
                }
            }
        }
    }

    
    for (int r = 0; r < BOX_ROWS; r++) { //testing every vertical move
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

    return found; //a valid move has been found and stored in *move
} // greedy heuristic alg: bot chooses the move with the highest immediate evaluation score without considering the entire future game.
