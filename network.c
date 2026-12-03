#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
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

#define LINE_SIZE 256

/* Shared resources between the server's two threads. */
typedef struct {
    Game *game;
    int socket_fd;
    pthread_mutex_t game_mutex;
    pthread_mutex_t send_mutex;
    pthread_cond_t turn_changed;
    int finished;
    unsigned long generation;
} ServerContext;


/* Creates a protected copy of the game before displaying it. */
static void server_display_state(ServerContext *ctx)
{
    Game snapshot;

    pthread_mutex_lock(&ctx->game_mutex);
    snapshot = *ctx->game;
    pthread_mutex_unlock(&ctx->game_mutex);

    board_display(&snapshot.board);
    game_print_scores(&snapshot);
}


/* Sends all bytes, even if send() sends only part of the message. */
static int send_all(int fd, const char *data, size_t length)
{
    size_t sent = 0;

    while (sent < length) {
        ssize_t n = send(fd, data + sent,
                         length - sent, MSG_NOSIGNAL);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0)
            return 0;

        sent += (size_t)n;
    }

    return 1;
}


static int send_line(int fd, const char *line)
{
    return send_all(fd, line, strlen(line));
}


/* Reads one complete newline-terminated TCP message. */
static int receive_line(int fd, char *buffer, size_t capacity)
{
    size_t used = 0;

    if (capacity == 0)
        return 0;

    while (1) {
        char ch;
        ssize_t n = recv(fd, &ch, 1, 0);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0)
            return 0;

        if (ch == '\n') {
            buffer[used] = '\0';
            return 1;
        }

        /* Reject oversized or malformed messages. */
        if (used + 1 >= capacity || ch == '\0')
            return 0;

        buffer[used++] = ch;
    }
}


/* Safely reads an integer from a network message. */
static int parse_integer(const char **cursor, int *result)
{
    const char *start = *cursor;

    while (isspace((unsigned char)*start))
        start++;

    errno = 0;

    char *end;
    long value = strtol(start, &end, 10);

    if (start == end ||
        errno == ERANGE ||
        value < INT_MIN ||
        value > INT_MAX) {
        return 0;
    }

    if (*end != '\0' &&
        !isspace((unsigned char)*end)) {
        return 0;
    }

    *result = (int)value;
    *cursor = end;

    return 1;
}


/* Extracts and validates the format of a MOVE message. */
static int decode_move(const char *line, Move *move)
{
    if (strncmp(line, "MOVE ", 5) != 0)
        return 0;

    const char *cursor = line + 5;

    if (!parse_integer(&cursor, &move->r1) ||
        !parse_integer(&cursor, &move->c1) ||
        !parse_integer(&cursor, &move->r2) ||
        !parse_integer(&cursor, &move->c2)) {
        return 0;
    }

    while (isspace((unsigned char)*cursor))
        cursor++;

    /* Reject extra characters after the four integers. */
    return *cursor == '\0';
}


/* Converts the game state into a message that can be sent
   through the TCP socket. */
static int encode_state(const Game *g, char *out, size_t size)
{
    int header_length = snprintf(out, size, "STATE %c %d %d ",
                                 g->current_player,
                                 g->score_a,
                                 g->score_b);

    const size_t board_length =
        (BOX_ROWS + 1) * BOX_COLS +
        BOX_ROWS * (BOX_COLS + 1) +
        BOX_ROWS * BOX_COLS;

    /* Make sure the complete message fits in the buffer. */
    if (header_length < 0 ||
        (size_t)header_length >= size ||
        board_length + 2 > size - (size_t)header_length) {
        return 0;
    }

    size_t p = (size_t)header_length;

    /* Encode horizontal edges. */
    for (int r = 0; r <= BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            out[p++] = g->board.horizontal[r][c] ? '1' : '0';
        }
    }

    /* Encode vertical edges. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c <= BOX_COLS; c++) {
            out[p++] = g->board.vertical[r][c] ? '1' : '0';
        }
    }

    /* Encode box owners. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            out[p++] = g->board.owner[r][c] == ' '
                       ? '_'
                       : g->board.owner[r][c];
        }
    }

    out[p++] = '\n';
    out[p] = '\0';

    return 1;
}


/* Reconstructs the game from a received STATE message. */
static int decode_state(const char *line, Game *g)
{
    if (strncmp(line, "STATE ", 6) != 0)
        return 0;

    const char *p = line + 6;

    char player = *p;

    if (player != 'A' && player != 'B')
        return 0;

    p++;

    if (*p != ' ')
        return 0;

    int a, b;

    if (!parse_integer(&p, &a) ||
        !parse_integer(&p, &b)) {
        return 0;
    }

    /* Validate the received scores. */
    if (a < 0 || a > TOTAL_BOXES ||
        b < 0 || b > TOTAL_BOXES ||
        a + b > TOTAL_BOXES) {
        return 0;
    }

    while (isspace((unsigned char)*p))
        p++;

    const int expected =
        (BOX_ROWS + 1) * BOX_COLS +
        BOX_ROWS * (BOX_COLS + 1) +
        BOX_ROWS * BOX_COLS;

    if (strlen(p) != (size_t)expected)
        return 0;

    /* Decode into a temporary game first.
       The original game is updated only if decoding succeeds. */
    Game decoded;
    game_init(&decoded);

    int k = 0;

    /* Decode horizontal edges. */
    for (int r = 0; r <= BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            char edge = p[k++];

            if (edge != '0' && edge != '1')
                return 0;

            decoded.board.horizontal[r][c] = (edge == '1');
        }
    }

    /* Decode vertical edges. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c <= BOX_COLS; c++) {
            char edge = p[k++];

            if (edge != '0' && edge != '1')
                return 0;

            decoded.board.vertical[r][c] = (edge == '1');
        }
    }

    /* Decode box owners. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            char owner = p[k++];

            if (owner != '_' && owner != 'A' && owner != 'B')
                return 0;

            decoded.board.owner[r][c] =
                owner == '_' ? ' ' : owner;
        }
    }

    decoded.current_player = player;
    decoded.score_a = a;
    decoded.score_b = b;

    *g = decoded;

    return 1;
}


/* Sends the authoritative game state to Player B.

   IMPORTANT: The calling thread must already hold game_mutex.
   This ensures that game states are sent in the correct order. */
static int server_send_state_locked(ServerContext *ctx)
{
    char message[LINE_SIZE];

    int success = 0;

    if (encode_state(ctx->game, message, sizeof message)) {

        pthread_mutex_lock(&ctx->send_mutex);

        success = send_line(ctx->socket_fd, message);

        pthread_mutex_unlock(&ctx->send_mutex);
    }

    if (!success) {
        ctx->finished = 1;

        pthread_cond_broadcast(&ctx->turn_changed);
    }

    return success;
}


/* Receiver thread:
   receives Player B's moves, validates them, updates the
   shared game and notifies the main thread. */
static void *client_receiver(void *argument)
{
    ServerContext *ctx = argument;
    char line[LINE_SIZE];

    while (receive_line(ctx->socket_fd, line, sizeof line)) {

        Move move;
        int valid_format = decode_move(line, &move);

        pthread_mutex_lock(&ctx->game_mutex);

        if (ctx->finished || game_is_over(ctx->game)) {
            pthread_mutex_unlock(&ctx->game_mutex);
            break;
        }

        /* Only accept legal moves when it is Player B's turn. */
        if (valid_format &&
            ctx->game->current_player == 'B' &&
            game_validate_move(ctx->game, &move) == NULL) {

            game_apply_move(ctx->game, &move);

            ctx->generation++;
        }

        /* Send the updated state before releasing the mutex. */
        int success = server_send_state_locked(ctx);

        /* Notify the main thread of the game update. */
        pthread_cond_broadcast(&ctx->turn_changed);

        pthread_mutex_unlock(&ctx->game_mutex);

        if (!success)
            break;
    }

    /* Notify the main thread that the connection has ended. */
    pthread_mutex_lock(&ctx->game_mutex);

    ctx->finished = 1;

    pthread_cond_broadcast(&ctx->turn_changed);

    pthread_mutex_unlock(&ctx->game_mutex);

    return NULL;
}


/* Creates, binds and listens on a TCP server socket. */
static int create_server_socket(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        perror("socket");
        return -1;
    }

    int reuse = 1;

    /* Allows the server to restart using the same port. */
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
                     &reuse, sizeof reuse);

    struct sockaddr_in address;

    memset(&address, 0, sizeof address);

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons((unsigned short)port);

    if (bind(fd, (struct sockaddr *)&address,
             sizeof address) < 0) {

        perror("bind");
        close(fd);
        return -1;
    }

    if (listen(fd, 1) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }

    return fd;
}


/* Runs the server, which is also Player A. */
int network_server_run(Game *game, int port)
{
    int listener = create_server_socket(port);

    if (listener < 0)
        return 0;

    printf("Waiting for the other player to connect on port %d...\n",
           port);

    struct sockaddr_in peer;
    socklen_t peer_length = sizeof peer;

    int client_fd = accept(listener,
                           (struct sockaddr *)&peer,
                           &peer_length);

    /* Only one remote player is needed. */
    close(listener);

    if (client_fd < 0) {
        perror("accept");
        return 0;
    }

    printf("Client connected. You are Player A; "
           "remote player is B.\n");

    /* Initialize the shared server context. */
    ServerContext ctx = {
        game,
        client_fd,
        PTHREAD_MUTEX_INITIALIZER,
        PTHREAD_MUTEX_INITIALIZER,
        PTHREAD_COND_INITIALIZER,
        0,
        0
    };

    pthread_t receiver;

    /* Create a separate thread for Player B's moves. */
    int status = pthread_create(&receiver, NULL,
                                client_receiver, &ctx);

    if (status != 0) {
        fprintf(stderr, "pthread_create: %s\n",
                strerror(status));

        close(client_fd);

        pthread_cond_destroy(&ctx.turn_changed);
        pthread_mutex_destroy(&ctx.send_mutex);
        pthread_mutex_destroy(&ctx.game_mutex);

        return 0;
    }

    /* Send the initial empty game state. */
    pthread_mutex_lock(&ctx.game_mutex);

    server_send_state_locked(&ctx);

    pthread_mutex_unlock(&ctx.game_mutex);

    server_display_state(&ctx);

    unsigned long displayed_generation = 0;

    /* Main thread: handles Player A's moves. */
    while (1) {

        pthread_mutex_lock(&ctx.game_mutex);

        unsigned long old_generation = displayed_generation;

        /* Wait while it is Player B's turn and there are
           no new game updates to display. */
        while (!game_is_over(game) &&
               game->current_player == 'B' &&
               ctx.generation == displayed_generation &&
               !ctx.finished) {

            pthread_cond_wait(&ctx.turn_changed,
                              &ctx.game_mutex);
        }

        int over = game_is_over(game);
        int disconnected = ctx.finished;
        char turn = game->current_player;

        displayed_generation = ctx.generation;

        /* Copy shared data while holding the mutex. */
        Game snapshot = *game;

        pthread_mutex_unlock(&ctx.game_mutex);

        if (over || disconnected)
            break;

        /* Display changes made by Player B. */
        if (displayed_generation != old_generation) {
            board_display(&snapshot.board);
            game_print_scores(&snapshot);
        }

        if (turn != 'A')
            continue;

        Move move;

        printf("\nYour turn (Player A). "
               "Enter four dot coordinates: ");

        fflush(stdout);

        /* Do not hold the mutex while waiting for user input. */
        InputResult result = input_read_move(&move);

        if (result == INPUT_END)
            break;

        if (result != INPUT_OK) {
            puts("Invalid input; use four integers.");
            continue;
        }

        /* Start the critical section. */
        pthread_mutex_lock(&ctx.game_mutex);

        /* Check whether Player B disconnected while
           Player A was entering the move. */
        if (ctx.finished || game_is_over(game)) {
            pthread_mutex_unlock(&ctx.game_mutex);
            break;
        }

        const char *error = game_validate_move(game, &move);

        if (game->current_player != 'A' || error != NULL) {

            pthread_mutex_unlock(&ctx.game_mutex);

            printf("Invalid move: %s\n",
                   error ? error : "It is not your turn.");

            continue;
        }

        /* Apply Player A's move to the shared game. */
        int claimed = game_apply_move(game, &move);

        /* Copy the state immediately after Player A's move. */
        snapshot = *game;

        /* Send the updated state before another thread
           can modify the game. */
        int success = server_send_state_locked(&ctx);

        pthread_mutex_unlock(&ctx.game_mutex);

        /* End of the critical section. */

        printf("You claimed %d box%s.\n",
               claimed, claimed == 1 ? "" : "es");

        board_display(&snapshot.board);
        game_print_scores(&snapshot);

        if (!success)
            break;
    }

    /* Copy the final game state safely and stop processing moves. */
    pthread_mutex_lock(&ctx.game_mutex);

    ctx.finished = 1;

    Game final_state = *game;

    int ended = game_is_over(&final_state);

    pthread_cond_broadcast(&ctx.turn_changed);

    pthread_mutex_unlock(&ctx.game_mutex);

    if (ended) {
        board_display(&final_state.board);
        game_print_result(&final_state);

        /* No additional STATE message is necessary:
           the final move already sent the updated state. */
    } else {
        puts("Network game ended because a player "
             "disconnected or input ended.");
    }

    /* Stop socket communication, then wait for the receiver
       thread before closing the socket. */
    shutdown(client_fd, SHUT_RDWR);

    pthread_join(receiver, NULL);

    close(client_fd);

    /* Release synchronization resources. */
    pthread_cond_destroy(&ctx.turn_changed);
    pthread_mutex_destroy(&ctx.send_mutex);
    pthread_mutex_destroy(&ctx.game_mutex);

    return 1;
}


/* Connects Player B to Player A's server. */
static int connect_to_server(const char *ip, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_in address;

    memset(&address, 0, sizeof address);

    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);

    /* Convert the printable IPv4 address into binary form. */
    if (inet_pton(AF_INET, ip, &address.sin_addr) != 1) {
        fprintf(stderr, "Invalid IPv4 address.\n");

        close(fd);
        return -1;
    }

    if (connect(fd, (struct sockaddr *)&address,
                sizeof address) < 0) {

        perror("connect");

        close(fd);
        return -1;
    }

    return fd;
}


/* Runs the remote client, which is Player B. */
int network_client_run(const char *server_ip, int port, Game *game)
{
    int fd = connect_to_server(server_ip, port);

    if (fd < 0)
        return 0;

    puts("Connected. You are Player B.");

    char line[LINE_SIZE];

    int success = 0;

    /* Receive game states from the server. */
    while (receive_line(fd, line, sizeof line)) {

        if (!decode_state(line, game)) {
            fprintf(stderr, "Received malformed game state.\n");
            break;
        }

        board_display(&game->board);
        game_print_scores(game);

        if (game_is_over(game)) {
            game_print_result(game);

            success = 1;
            break;
        }

        /* Wait for another state if it is Player A's turn. */
        if (game->current_player != 'B') {
            puts("Waiting for Player A...");
            continue;
        }

        Move move;

        /* Keep asking until Player B enters a valid move. */
        while (1) {

            printf("\nYour turn (Player B). "
                   "Enter four dot coordinates: ");

            fflush(stdout);

            InputResult result = input_read_move(&move);

            if (result == INPUT_END) {
                shutdown(fd, SHUT_RDWR);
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

        /* Convert the move into a network message. */
        char request[LINE_SIZE];

        snprintf(request, sizeof request,
                 "MOVE %d %d %d %d\n",
                 move.r1, move.c1,
                 move.r2, move.c2);

        /* Send the move to the server. */
        if (!send_line(fd, request)) {
            puts("Connection lost while sending move.");
            break;
        }

        /* The client does not apply the move itself.
           It waits for the authoritative STATE message
           from the server. */
    }

    if (!success) {
        puts("Network game ended before completion.");
    }

    close(fd);

    return success;
}
