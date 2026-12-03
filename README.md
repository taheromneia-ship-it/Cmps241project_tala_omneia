# Dots and Boxes

Dots and Boxes is a two-player, console-based game implemented in C.

The game board consists of 4 rows and 5 columns, containing a total of 20 boxes and 49 possible edges.

The project is divided into three sprints:

- **Sprint 1:** Local two-player game.
- **Sprint 2:** Single-player game against a bot using a greedy heuristic algorithm.
- **Sprint 3:** Network multiplayer using TCP sockets and multithreading.

## Project Files

| File | Description |
|---|---|
| `main.c` | Initializes the game, displays the menu and controls local gameplay. |
| `board.c` | Initializes and displays the game board. |
| `board.h` | Defines the board dimensions, structure and function declarations. |
| `game.c` | Validates moves, detects completed boxes, manages scores and turns, and declares the winner. |
| `game.h` | Defines the Move and Game structures and game function declarations. |
| `input.c` | Reads and validates player input. |
| `input.h` | Defines input results and declares the input function. |
| `bot.c` | Implements the greedy heuristic algorithm for selecting moves. |
| `bot.h` | Declares the bot's move-selection function. |
| `network.c` | Implements TCP communication, multithreading and synchronization. |
| `network.h` | Declares the network server and client functions. |
| `Makefile` | Provides compilation, execution, debugging and memory-checking commands. |

## Building and Running the Game

The project requires a Linux environment with GCC, Make and POSIX thread support.

To compile the project, execute:

`make`

To launch the game:

`./dots`

Alternatively, compile and launch the game using:

`make run`

To remove compiled files:

`make clean`

## Game Modes

When the program starts, the user can select one of four modes:

1. Two local players.
2. Play against the bot.
3. Network host (Player A).
4. Network join (Player B).

## Entering Moves

Players enter four integers representing the coordinates of two adjacent dots in the following format:

`row1 col1 row2 col2`

Dot coordinates are zero-based:

- Rows: 0 to 4.
- Columns: 0 to 5.

Examples:

- `0 0 0 1`: Horizontal edge.
- `0 0 1 0`: Vertical edge.

A move is rejected if the coordinates are outside the board, the dots are not horizontally or vertically adjacent, the edge has already been drawn, or the input format is invalid.

Invalid moves do not modify the game state or change the current player's turn.

When a player completes one or more boxes, they receive the corresponding points and get another turn. Otherwise, the turn passes to the other player.

The game ends when all 20 boxes have been claimed. The player with the highest score wins.

## Sprint 1: Local Multiplayer

Sprint 1 implements the basic two-player console version of Dots and Boxes.

The implementation includes:

- Board initialization and display.
- Move input and validation.
- Box-completion detection.
- Score management.
- Turn handling.
- Winner declaration.

Both players use the same machine and take turns entering moves.

## Sprint 2: Playing Against the Bot

Sprint 2 introduces a computer-controlled opponent using a greedy heuristic algorithm.

The bot evaluates every available legal move and selects the move with the highest evaluation score.

The evaluation function is:

`score = captures * 1000 - danger * 110`

Where:

- `captures` represents the number of boxes completed by the move.
- `danger` represents the number of adjacent boxes that have three sides after the move.

The strategy prioritizes capturing boxes while avoiding moves that could give the opponent an opportunity to score.

The bot makes decisions based on the current board without exploring the entire future game.

## Sprint 3: Network Multiplayer and Multithreading

Sprint 3 allows two players to play against each other on separate machines through a TCP connection.

### Network Programming

The game uses a client-server architecture:

- Player A acts as the server.
- Player B acts as the client.
- Both machines communicate through TCP port 5050.
- The server maintains the authoritative game state.
- The client sends its moves to the server and receives updated game states.

The implementation uses the POSIX socket API, including `socket()`, `bind()`, `listen()`, `accept()`, `connect()`, `read()`, `write()` and `close()`.

### Multithreading and Synchronization

The server uses two threads:

- The main thread handles Player A's input and moves.
- The receiver thread handles moves received from Player B.

Both threads share the same game structure. A mutex protects the shared game data to prevent race conditions.

A condition variable allows the main thread to wait for updates from Player B without continuously checking the game state.

Thread creation and termination are managed using `pthread_create()` and `pthread_join()`.

### Starting a Network Game

Both machines must be able to communicate over the network.

On the host machine:

1. Launch the game using `./dots`.
2. Select mode 3.
3. Wait for Player B to connect.

On the client machine:

1. Launch the game using `./dots`.
2. Select mode 4.
3. Enter the host machine's IPv4 address.

The host's IPv4 address can be obtained using the Linux command:

`ip a`

For local testing using two terminals on the same machine, enter `127.0.0.1` as the server address.

## Debugging with GDB

To launch the program under GDB:

`make debug`

Useful GDB commands include:

- `break game_apply_move`: Sets a breakpoint where a move is applied.
- `run`: Starts the program.
- `print game->current_player`: Displays the current player when the game pointer is in scope.
- `next`: Executes the next line of code.
- `continue`: Resumes execution until the next breakpoint.
- `info threads`: Displays the currently active threads.
- `quit`: Exits GDB.

## Memory Checking with Valgrind

To check for memory errors and memory leaks:

`make valgrind`

The game uses fixed-size data structures without explicitly allocating dynamic memory.

## Multithreading Checking with Helgrind

To check for potential race conditions and synchronization errors:

`make helgrind`

Select network host mode and connect another instance of the game to test the multithreaded implementation.

## Linux Virtual Machine and Automatic Startup

The game is designed to run on a Linux distribution without requiring a graphical user interface, such as Alpine Linux.

Automatic game startup requires additional operating-system and virtual-machine configuration.

The virtual machine must be configured to log in automatically and launch the game executable at startup.

Automatic login should only be enabled in a dedicated and appropriately secured virtual machine.
