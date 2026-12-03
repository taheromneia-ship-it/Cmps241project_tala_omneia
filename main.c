#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "game.h"
#include "input.h"
#include "bot.h"
#include "network.h"

#define DEFAULT_PORT 5050

static int read_mode(void)
{
    char line[64];

    printf("=== Dots and Boxes ===\n");
    printf("1. Two local players\n");
    printf("2. Play against the bot\n");
    printf("3. Network host (Player A)\n");
    printf("4. Network join (Player B)\n");
    printf("Select mode: ");
    fflush(stdout);

    if (!fgets(line, sizeof line, stdin))
        return 0;

    char *choice = line + strspn(line, " \t");

    if (*choice < '1' || *choice > '4')
        return 0;

    int mode = *choice - '0';

    choice++;
    choice += strspn(choice, " \t\r\n");

    if (*choice != '\0' || strchr(line, '\n') == NULL)
        return 0;

    return mode;
}

static int run_local_game(Game *game, int mode)
{
    puts("\nComplete a box to score and take another turn.");
    puts("Moves: row1 col1 row2 col2 (example: 0 0 0 1)");
    printf("Dot rows: 0-%d | Dot columns: 0-%d\n", BOX_ROWS, BOX_COLS);
    puts("Press Ctrl+D at an empty prompt to exit.");
    board_display(&game->board);
    game_print_scores(game);

    while (!game_is_over(game)) {
        Move move;
        int bot_turn = (mode == 2 && game->current_player == 'B');
        if (bot_turn) {
            puts("\nBot B is thinking...");
            if (!bot_choose_move(game, &move)) {
                fprintf(stderr, "Bot could not find a valid move.\n");
                return 0;
            }
            printf("Bot B plays: %d %d %d %d\n",
                   move.r1, move.c1, move.r2, move.c2);
        } else {
            printf("\nPlayer %c, enter your move: ", game->current_player);
            fflush(stdout);
            InputResult result = input_read_move(&move);
            if (result == INPUT_END) {
                puts("\nInput ended. Game stopped.");
                return 1;
            }
            if (result != INPUT_OK) {
                puts("Invalid input. Enter exactly four integers.");
                continue;
            }
            const char *error = game_validate_move(game, &move);
            if (error != NULL) {
                printf("Invalid move: %s\n", error);
                continue;
            }
        }

        char player = game->current_player;
        int claimed = game_apply_move(game, &move);
        board_display(&game->board);
        game_print_scores(game);
        if (claimed > 0) {
            printf("Player %c claimed %d box%s!\n", player, claimed,
                   claimed == 1 ? "" : "es");
            if (!game_is_over(game)) printf("Player %c plays again.\n", player);
        }
    }
    game_print_result(game);
    return 1;
}

int main(void)
{
    Game game;
    game_init(&game);
    int mode = read_mode();

    if (mode == 1 || mode == 2)
        return run_local_game(&game, mode) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (mode == 3)
        return network_server_run(&game, DEFAULT_PORT) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (mode == 4) {
        char ip[64];
        printf("Enter host IPv4 address (e.g., 192.168.1.10): ");
        fflush(stdout);

        if (!fgets(ip, sizeof ip, stdin))
        return EXIT_FAILURE;
        ip[strcspn(ip, "\r\n")] = '\0';
        return network_client_run(ip, DEFAULT_PORT, &game) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    puts("Invalid choice.");
    return EXIT_FAILURE;
}
