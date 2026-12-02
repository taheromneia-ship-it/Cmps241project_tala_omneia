#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "network.h"
#include "board.h"
#include "input.h"

#define DEFAULT_PORT 5050
#define LINE_SIZE 256

typedef struct {
    Game *game;
    int socket_fd;
    pthread_mutex_t game_mutex;
    pthread_mutex_t send_mutex;
    pthread_cond_t turn_changed;
    int finished;
    unsigned long generation;
} ServerContext;

static int send_all(int fd, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length) {
        ssize_t n = send(fd, data + sent, length - sent, 0);
        if (n <= 0) return 0;
        sent += (size_t)n;
    }
    return 1;
}

static int send_line(int fd, const char *line)
{
    return send_all(fd, line, strlen(line));
}

/* Read one newline-terminated message. Handles fragmented TCP packets. */
static int receive_line(int fd, char *buffer, size_t capacity)
{
    size_t used = 0;
    while (used + 1 < capacity) {
        char ch;
        ssize_t n = recv(fd, &ch, 1, 0);
        if (n <= 0) return 0;
        if (ch == '\n') break;
        buffer[used++] = ch;
    }
    buffer[used] = '\0';
    return 1;
}

/* One compact line carries the whole board, turn, and scores. */
static void encode_state(const Game *g, char *out, size_t size)
{
    size_t p = (size_t)snprintf(out, size, "STATE %c %d %d ",
                              g->current_player, g->score_a, g->score_b);
    for (int r = 0; r <= BOX_ROWS; r++)
        for (int c = 0; c < BOX_COLS; c++)
            out[p++] = g->board.horizontal[r][c] ? '1' : '0';
    for (int r = 0; r < BOX_ROWS; r++)
        for (int c = 0; c <= BOX_COLS; c++)
            out[p++] = g->board.vertical[r][c] ? '1' : '0';
    for (int r = 0; r < BOX_ROWS; r++)
        for (int c = 0; c < BOX_COLS; c++)
            out[p++] = g->board.owner[r][c] == ' ' ? '_' : g->board.owner[r][c];
    out[p++] = '\n';
    out[p] = '\0';
}

static int decode_state(const char *line, Game *g)
{
    char player;
    int a, b;
    int offset = 0;
    if (sscanf(line, "STATE %c %d %d %n", &player, &a, &b, &offset) != 3)
        return 0;
    const char *p = line + offset;
    const int expected = (BOX_ROWS + 1) * BOX_COLS + BOX_ROWS * (BOX_COLS + 1)
                        + BOX_ROWS * BOX_COLS;
    if ((int)strlen(p) < expected) return 0;
    board_init(&g->board);
    int k = 0;
    for (int r = 0; r <= BOX_ROWS; r++)
        for (int c = 0; c < BOX_COLS; c++)
            g->board.horizontal[r][c] = p[k++] == '1';
    for (int r = 0; r < BOX_ROWS; r++)
        for (int c = 0; c <= BOX_COLS; c++)
            g->board.vertical[r][c] = p[k++] == '1';
    for (int r = 0; r < BOX_ROWS; r++)
        for (int c = 0; c < BOX_COLS; c++) {
            char owner = p[k++];
            g->board.owner[r][c] = owner == '_' ? ' ' : owner;
        }
    g->current_player = player;
    g->score_a = a;
    g->score_b = b;
    return 1;
}

static void server_send_state(ServerContext *ctx)
{
    char message[LINE_SIZE];
    pthread_mutex_lock(&ctx->game_mutex);
    encode_state(ctx->game, message, sizeof message);
    pthread_mutex_unlock(&ctx->game_mutex);

    pthread_mutex_lock(&ctx->send_mutex);
    (void)send_line(ctx->socket_fd, message);
    pthread_mutex_unlock(&ctx->send_mutex);
}

/* Receiver thread: accepts only B's move requests and changes shared state
   while holding the mutex. It signals the main thread after a valid move. */
static void *client_receiver(void *argument)
{
    ServerContext *ctx = argument;
    char line[LINE_SIZE];

    while (receive_line(ctx->socket_fd, line, sizeof line)) {
        Move move;
        if (sscanf(line, "MOVE %d %d %d %d", &move.r1, &move.c1,
                   &move.r2, &move.c2) != 4) {
            server_send_state(ctx);
            continue;
        }

        pthread_mutex_lock(&ctx->game_mutex);
        if (!game_is_over(ctx->game) && ctx->game->current_player == 'B' &&
            game_validate_move(ctx->game, &move) == NULL) {
            (void)game_apply_move(ctx->game, &move);
            ctx->generation++;
            pthread_cond_broadcast(&ctx->turn_changed);
        }
        pthread_mutex_unlock(&ctx->game_mutex);
        server_send_state(ctx);
    }

    pthread_mutex_lock(&ctx->game_mutex);
    ctx->finished = 1;
    pthread_cond_broadcast(&ctx->turn_changed);
    pthread_mutex_unlock(&ctx->game_mutex);
    return NULL;
}

static int create_server_socket(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);

    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons((unsigned short)port);

    if (bind(fd, (struct sockaddr *)&address, sizeof address) < 0 ||
        listen(fd, 1) < 0) {
        perror("Server socket setup");
        close(fd);
        return -1;
    }
    return fd;
}

int network_server_run(Game *game, int port)
{
    int listener = create_server_socket(port);
    if (listener < 0) return 0;
    printf("Waiting for the other player to connect on port %d...\n", port);

    struct sockaddr_in peer;
    socklen_t peer_length = sizeof peer;
    int client_fd = accept(listener, (struct sockaddr *)&peer, &peer_length);
    close(listener);
    if (client_fd < 0) {
        perror("accept");
        return 0;
    }
    printf("Client connected. You are Player A; remote player is B.\n");

    ServerContext ctx = { game, client_fd, PTHREAD_MUTEX_INITIALIZER,
                         PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0 };
    pthread_t receiver;
    if (pthread_create(&receiver, NULL, client_receiver, &ctx) != 0) {
        perror("pthread_create");
        close(client_fd);
        return 0;
    }

    server_send_state(&ctx);
    board_display(&game->board);
    game_print_scores(game);

    unsigned long displayed_generation = 0;
    while (1) {
        pthread_mutex_lock(&ctx.game_mutex);
        unsigned long old_generation = displayed_generation;
        while (!game_is_over(game) && game->current_player == 'B' &&
               ctx.generation == displayed_generation && !ctx.finished)
            pthread_cond_wait(&ctx.turn_changed, &ctx.game_mutex);
        int over = game_is_over(game);
        int disconnected = ctx.finished;
        char turn = game->current_player;
        displayed_generation = ctx.generation;
        pthread_mutex_unlock(&ctx.game_mutex);

        if (over || disconnected) break;
        if (displayed_generation != old_generation) {
            board_display(&game->board);
            game_print_scores(game);
        }
        if (turn != 'A') continue;

        Move move;
        printf("\nYour turn (Player A). Enter four dot coordinates: ");
        fflush(stdout);
        InputResult result = input_read_move(&move);
        if (result == INPUT_END) break;
        if (result != INPUT_OK) {
            puts("Invalid input; use four integers.");
            continue;
        }

        pthread_mutex_lock(&ctx.game_mutex);
        const char *error = game_validate_move(game, &move);
        if (game->current_player != 'A' || error != NULL) {
            pthread_mutex_unlock(&ctx.game_mutex);
            printf("Invalid move: %s\n", error ? error : "It is not your turn.");
            continue;
        }
        int claimed = game_apply_move(game, &move);
        pthread_mutex_unlock(&ctx.game_mutex);

        printf("You claimed %d box(es).\n", claimed);
        board_display(&game->board);
        game_print_scores(game);
        server_send_state(&ctx);
    }

    pthread_mutex_lock(&ctx.game_mutex);
    int ended = game_is_over(game);
    pthread_mutex_unlock(&ctx.game_mutex);
    if (ended) {
        board_display(&game->board);
        game_print_result(game);
        server_send_state(&ctx);
    } else {
        puts("Network game ended because a player disconnected or input ended.");
    }

    shutdown(client_fd, SHUT_RDWR);
    close(client_fd);
    pthread_join(receiver, NULL);
    pthread_cond_destroy(&ctx.turn_changed);
    pthread_mutex_destroy(&ctx.send_mutex);
    pthread_mutex_destroy(&ctx.game_mutex);
    return 1;
}

static int connect_to_server(const char *ip, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, ip, &address.sin_addr) != 1 ||
        connect(fd, (struct sockaddr *)&address, sizeof address) < 0) {
        perror("Connect");
        close(fd);
        return -1;
    }
    return fd;
}

int network_client_run(const char *server_ip, int port, Game *game)
{
    int fd = connect_to_server(server_ip, port);
    if (fd < 0) return 0;
    puts("Connected. You are Player B.");

    char line[LINE_SIZE];
    while (receive_line(fd, line, sizeof line)) {
        if (!decode_state(line, game)) {
            fprintf(stderr, "Received malformed game state.\n");
            break;
        }
        board_display(&game->board);
        game_print_scores(game);

        if (game_is_over(game)) {
            game_print_result(game);
            break;
        }
        if (game->current_player != 'B') {
            printf("Waiting for Player A...\n");
            continue;
        }

        Move move;
        while (1) {
            printf("\nYour turn (Player B). Enter four dot coordinates: ");
            fflush(stdout);
            InputResult result = input_read_move(&move);
            if (result == INPUT_END) {
                close(fd);
                return 1;
            }
            if (result != INPUT_OK) {
                puts("Invalid input; enter four integers.");
                continue;
            }
            const char *error = game_validate_move(game, &move);
            if (error != NULL) {
                printf("Invalid move: %s\n", error);
                continue;
            }
            break;
        }

        char request[LINE_SIZE];
        snprintf(request, sizeof request, "MOVE %d %d %d %d\n",
                 move.r1, move.c1, move.r2, move.c2);
        if (!send_line(fd, request)) {
            puts("Connection lost while sending move.");
            break;
        }
        /* Server sends the authoritative updated state after each request. */
    }
    close(fd);
    return 1;
}
