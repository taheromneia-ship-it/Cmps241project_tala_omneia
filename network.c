#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "network.h"
#include "board.h"
#include "input.h"

#define LINE_SIZE 256

/* Shared data between the main and receiver threads. */
typedef struct {
    Game *game;
    int socket_fd;
    pthread_mutex_t game_mutex;
    pthread_cond_t turn_changed;
    int finished;
    int updated;
} ServerContext;


/* Write the entire message to the socket. */
static int send_line(int fd, const char *line)
{
    size_t length = strlen(line);
    size_t sent = 0;

    while (sent < length) {
        ssize_t n = write(fd, line + sent, length - sent);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0)
            return 0;

        sent += (size_t)n;
    }

    return 1;
}


/* Read characters until a complete message is received. */
static int receive_line(int fd, char *buffer, size_t capacity)
{
    size_t used = 0;

    while (used + 1 < capacity) {
        char ch;

        ssize_t n = read(fd, &ch, 1);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0)
            return 0;

        if (ch == '\n') {
            buffer[used] = '\0';
            return 1;
        }

        if (ch == '\0')
            return 0;

        buffer[used++] = ch;
    }

    return 0;
}


/* Safely convert part of a received message to an integer. */
static int read_integer(const char **cursor, int *value)
{
    const char *start = *cursor;

    while (isspace((unsigned char)*start))
        start++;

    char *end;
    errno = 0;

    long number = strtol(start, &end, 10);

    if (start == end ||
        errno == ERANGE ||
        number < INT_MIN ||
        number > INT_MAX)
        return 0;

    if (*end != '\0' &&
        !isspace((unsigned char)*end))
        return 0;

    *value = (int)number;
    *cursor = end;

    return 1;
}


/* Extract the four coordinates from a MOVE message. */
static int decode_move(const char *line, Move *move)
{
    if (strncmp(line, "MOVE ", 5) != 0)
        return 0;

    const char *p = line + 5;

    if (!read_integer(&p, &move->r1) ||
        !read_integer(&p, &move->c1) ||
        !read_integer(&p, &move->r2) ||
        !read_integer(&p, &move->c2))
        return 0;

    while (isspace((unsigned char)*p))
        p++;

    return *p == '\0';
}


/* Convert the game state into a string for transmission. */
static int encode_state(const Game *game, char *out, size_t size)
{
    int header = snprintf(out, size, "STATE %c %d %d ",
                          game->current_player,
                          game->score_a,
                          game->score_b);

    size_t board_length =
        (BOX_ROWS + 1) * BOX_COLS +
        BOX_ROWS * (BOX_COLS + 1) +
        TOTAL_BOXES;

    if (header < 0 ||
        (size_t)header >= size ||
        board_length + 2 > size - (size_t)header)
        return 0;

    size_t p = (size_t)header;

    /* Horizontal edges. */
    for (int r = 0; r <= BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            out[p++] = game->board.horizontal[r][c]
                       ? '1' : '0';
        }
    }

    /* Vertical edges. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c <= BOX_COLS; c++) {
            out[p++] = game->board.vertical[r][c]
                       ? '1' : '0';
        }
    }

    /* Box owners. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            out[p++] = game->board.owner[r][c] == ' '
                       ? '_'
                       : game->board.owner[r][c];
        }
    }

    out[p++] = '\n';
    out[p] = '\0';

    return 1;
}


/* Reconstruct the game from the received STATE message. */
static int decode_state(const char *line, Game *game)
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

    if (!read_integer(&p, &a) ||
        !read_integer(&p, &b))
        return 0;

    if (a < 0 || a > TOTAL_BOXES ||
        b < 0 || b > TOTAL_BOXES ||
        a + b > TOTAL_BOXES)
        return 0;

    while (isspace((unsigned char)*p))
        p++;

    int expected =
        (BOX_ROWS + 1) * BOX_COLS +
        BOX_ROWS * (BOX_COLS + 1) +
        TOTAL_BOXES;

    if (strlen(p) != (size_t)expected)
        return 0;

    Game decoded;
    game_init(&decoded);

    int k = 0;

    /* Reconstruct horizontal edges. */
    for (int r = 0; r <= BOX_ROWS; r++) {
        for (int c = 0; c < BOX_COLS; c++) {
            char edge = p[k++];

            if (edge != '0' && edge != '1')
                return 0;

            decoded.board.horizontal[r][c] = (edge == '1');
        }
    }

    /* Reconstruct vertical edges. */
    for (int r = 0; r < BOX_ROWS; r++) {
        for (int c = 0; c <= BOX_COLS; c++) {
            char edge = p[k++];

            if (edge != '0' && edge != '1')
                return 0;

            decoded.board.vertical[r][c] = (edge == '1');
        }
    }

    /* Reconstruct box owners. */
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

    *game = decoded;

    return 1;
}


/* Send the current game state to Player B.
   Called while holding game_mutex, or before creating
   the receiver thread. */
static int server_send_state(ServerContext *ctx)
{
    char message[LINE_SIZE];

    if (!encode_state(ctx->game, message, sizeof message) ||
        !send_line(ctx->socket_fd, message)) {

        ctx->finished = 1;
        return 0;
    }

    return 1;
}


/* Receiver thread: handles moves received from Player B. */
static void *client_receiver(void *argument)
{
    ServerContext *ctx = argument;
    char line[LINE_SIZE];

    while (receive_line(ctx->socket_fd, line, sizeof line)) {

        Move move;
        int valid_format = decode_move(line, &move);

        /* Lock shared game data before accessing it. */
        pthread_mutex_lock(&ctx->game_mutex);

        if (ctx->finished || game_is_over(ctx->game)) {
            pthread_mutex_unlock(&ctx->game_mutex);
            break;
        }

        /* Validate and apply Player B's move. */
        if (valid_format &&
            ctx->game->current_player == 'B' &&
            game_validate_move(ctx->game, &move) == NULL) {

            game_apply_move(ctx->game, &move);

            ctx->updated = 1;
        }

        /* Send the current state back to Player B. */
        int success = server_send_state(ctx);
        int over = game_is_over(ctx->game);

        /* Notify the main thread of the update. */
        pthread_cond_signal(&ctx->turn_changed);

        pthread_mutex_unlock(&ctx->game_mutex);

        if (!success || over)
            break;
    }

    /* Notify the main thread that communication ended. */
    pthread_mutex_lock(&ctx->game_mutex);

    ctx->finished = 1;

    pthread_cond_signal(&ctx->turn_changed);

    pthread_mutex_unlock(&ctx->game_mutex);

    return NULL;
}


/* Create the listening server socket.
   Based on the TCP server example from Lecture 18. */
static int create_server_socket(int port)
{
    /* Step 1: Create socket. */
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);

    if (server_fd < 0) {
        perror("socket failed");
        return -1;
    }

    /* Allow the server to reuse its port after restarting. */
    int reuse = 1;

    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
               &reuse, sizeof reuse);

    /* Step 2: Specify the server address. */
    struct sockaddr_in address;

    memset(&address, 0, sizeof address);

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons((unsigned short)port);

    /* Step 3: Bind socket to IP address and port. */
    if (bind(server_fd, (struct sockaddr *)&address,
             sizeof address) < 0) {

        perror("bind failed");
        close(server_fd);
        return -1;
    }

    /* Step 4: Listen for an incoming connection. */
    if (listen(server_fd, 1) < 0) {
        perror("listen failed");
        close(server_fd);
        return -1;
    }

    return server_fd;
}


/* Run the game as the server (Player A). */
int network_server_run(Game *game, int port)
{
    /* Prevent the program from terminating if a socket
       is written to after the other player disconnects. */
    signal(SIGPIPE, SIG_IGN);

    int server_fd = create_server_socket(port);

    if (server_fd < 0)
        return 0;

    printf("Waiting for Player B on port %d...\n", port);

    struct sockaddr_in address;
    socklen_t addrlen = sizeof address;

    /* Step 5: Accept the remote player's connection. */
    int client_fd = accept(server_fd,
                           (struct sockaddr *)&address,
                           &addrlen);

    close(server_fd);

    if (client_fd < 0) {
        perror("accept failed");
        return 0;
    }

    printf("Client connected. You are Player A.\n");

    /* Initialize the shared data. */
    ServerContext ctx = {
        game,
        client_fd,
        PTHREAD_MUTEX_INITIALIZER,
        PTHREAD_COND_INITIALIZER,
        0,
        0
    };

    /* Send the initial game before creating the thread. */
    if (!server_send_state(&ctx)) {
        close(client_fd);
        pthread_cond_destroy(&ctx.turn_changed);
        pthread_mutex_destroy(&ctx.game_mutex);
        return 0;
    }

    board_display(&game->board);
    game_print_scores(game);

    /* Create a thread to receive Player B's moves. */
    pthread_t receiver;

    int status = pthread_create(&receiver, NULL,
                                client_receiver, &ctx);

    if (status != 0) {
        fprintf(stderr, "pthread_create: %s\n",
                strerror(status));

        close(client_fd);
        pthread_cond_destroy(&ctx.turn_changed);
        pthread_mutex_destroy(&ctx.game_mutex);

        return 0;
    }

    /* Main thread: handles Player A's moves. */
    while (1) {

        pthread_mutex_lock(&ctx.game_mutex);

        /* Wait if it is Player B's turn and there is
           no new update to display. */
        while (game->current_player == 'B' &&
               !ctx.updated &&
               !ctx.finished &&
               !game_is_over(game)) {

            pthread_cond_wait(&ctx.turn_changed,
                              &ctx.game_mutex);
        }

        int over = game_is_over(game);
        int finished = ctx.finished;
        int updated = ctx.updated;

        char turn = game->current_player;

        /* Copy the shared game before releasing the lock. */
        Game snapshot = *game;

        ctx.updated = 0;

        pthread_mutex_unlock(&ctx.game_mutex);

        if (over || finished)
            break;

        /* Display changes made by Player B. */
        if (updated) {
            board_display(&snapshot.board);
            game_print_scores(&snapshot);
        }

        if (turn != 'A')
            continue;

        /* Read Player A's move. */
        Move move;

        printf("\nYour turn (Player A). Enter your move: ");
        fflush(stdout);

        InputResult result = input_read_move(&move);

        if (result == INPUT_END)
            break;

        if (result != INPUT_OK) {
            puts("Invalid input. Enter four integers.");
            continue;
        }

        /* Critical section: accessing the shared game. */
        pthread_mutex_lock(&ctx.game_mutex);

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

        int claimed = game_apply_move(game, &move);

        snapshot = *game;

        /* Send the updated game to Player B. */
        int success = server_send_state(&ctx);

        pthread_mutex_unlock(&ctx.game_mutex);

        /* End of critical section. */

        board_display(&snapshot.board);
        game_print_scores(&snapshot);

        if (claimed > 0) {
            printf("You claimed %d box%s!\n",
                   claimed, claimed == 1 ? "" : "es");
        }

        if (!success)
            break;
    }

    /* Safely access the final game state. */
    pthread_mutex_lock(&ctx.game_mutex);

    ctx.finished = 1;

    Game final_state = *game;

    pthread_mutex_unlock(&ctx.game_mutex);

    int ended = game_is_over(&final_state);

    if (ended) {
        board_display(&final_state.board);
        game_print_result(&final_state);
    } else {
        puts("Network game stopped before completion.");
    }

    /* Stop socket communication to unblock the receiver. */
    shutdown(client_fd, SHUT_RDWR);

    /* Wait for the receiver thread to finish. */
    pthread_join(receiver, NULL);

    close(client_fd);

    /* Release synchronization resources. */
    pthread_cond_destroy(&ctx.turn_changed);
    pthread_mutex_destroy(&ctx.game_mutex);

    return 1;
}


/* Connect to the server.
   Based on the TCP client example from Lecture 18. */
static int connect_to_server(const char *ip, int port)
{
    /* Step 1: Create socket. */
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        perror("socket failed");
        return -1;
    }

    /* Step 2: Specify the server address. */
    struct sockaddr_in address;

    memset(&address, 0, sizeof address);

    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);

    /* Convert the IPv4 address from text to binary. */
    if (inet_pton(AF_INET, ip, &address.sin_addr) != 1) {
        puts("Invalid IPv4 address.");
        close(fd);
        return -1;
    }

    /* Step 3: Connect to the server. */
    if (connect(fd, (struct sockaddr *)&address,
                sizeof address) < 0) {

        perror("connect failed");
        close(fd);
        return -1;
    }

    return fd;
}


/* Run the game as the client (Player B). */
int network_client_run(const char *server_ip, int port,
                       Game *game)
{
    signal(SIGPIPE, SIG_IGN);

    int fd = connect_to_server(server_ip, port);

    if (fd < 0)
        return 0;

    puts("Connected. You are Player B.");

    char line[LINE_SIZE];
    int success = 0;

    /* Receive the current game state from the server. */
    while (receive_line(fd, line, sizeof line)) {

        if (!decode_state(line, game)) {
            puts("Invalid game state received.");
            break;
        }

        board_display(&game->board);
        game_print_scores(game);

        if (game_is_over(game)) {
            game_print_result(game);
            success = 1;
            break;
        }

        /* Wait if it is Player A's turn. */
        if (game->current_player != 'B') {
            puts("Waiting for Player A...");
            continue;
        }

        Move move;

        /* Keep asking until Player B enters a valid move. */
        while (1) {
            printf("\nYour turn (Player B). Enter your move: ");
            fflush(stdout);

            InputResult result = input_read_move(&move);

            if (result == INPUT_END) {
                close(fd);
                return 1;
            }

            if (result != INPUT_OK) {
                puts("Invalid input. Enter four integers.");
                continue;
            }

            const char *error = game_validate_move(game, &move);

            if (error != NULL) {
                printf("Invalid move: %s\n", error);
                continue;
            }

            break;
        }

        /* Convert the move into a message. */
        char request[LINE_SIZE];

        snprintf(request, sizeof request,
                 "MOVE %d %d %d %d\n",
                 move.r1, move.c1,
                 move.r2, move.c2);

        /* Send Player B's move to the server. */
        if (!send_line(fd, request)) {
            puts("Connection lost.");
            break;
        }

        /* Wait for the updated game state from the server. */
    }

    if (!success)
        puts("Network game stopped before completion.");

    close(fd);

    return success;
}
