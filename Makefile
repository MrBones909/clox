# Compiler and flags
CC = gcc
LOCAL_CFLAGS = -Iinclude -Wall -Wextra -std=c17 -g

# Output directories
BIN_DIR = bin
OBJ_DIR = build

# Source files
SRC_DIR = src
SRC = $(wildcard src/*.c)

# Object files
OBJ = $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRC))

# Output binary
BIN = $(BIN_DIR)/clox

.PHONY: default all test clean bear DEBUG_CODE DEBUG_STACK DEBUG_TRACE DEBUG

# Default target
default: bear

# Run all targets
all: clean $(BIN)

# Link object files into final binary
$(BIN): $(OBJ)
	@mkdir -p $(BIN_DIR)
	$(CC) $(OBJ) -o $(BIN)

# Compile each C file into an object file
$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(OBJ_DIR)
	$(CC) $(LOCAL_CFLAGS) $(CFLAGS) -c $< -o $@

# Run test
test: $(BIN)
	@if command -v rlwrap >/dev/null 2>&1; then		\
		rlwrap ./$(BIN);							\
	else											\
		./$(BIN);									\
	fi

# Clean build artifacts and configuration
clean:
	@if [ -f $(BIN) ]; then									\
		rm -rf $(OBJ_DIR) $(BIN_DIR) compile_commands.json;	\
	fi

# Make with bear configuration tool
bear:
	@if command -v bear >/dev/null 2>&1; then				 		\
		bear -- make all;											\
	else															\
		echo "Bear clang configuration generator not installed." 	\
		      "Try installing it from your package manager or"	 	\
			  "GitHub: https://github.com/rizsotto/bear"; 		 	\
	make all;														\
	fi

DEBUG_CODE:
	@make CFLAGS=-DDEBUG_PRINT_CODE

DEBUG_STACK:
	@make CFLAGS=-DDEBUG_STACK_TRACE

DEBUG_TRACE:
	@make CFLAGS="-DDEBUG_STACK_TRACE -DDEBUG_TRACE_EXECUTION"

DEBUG:
	@make CFLAGS="-DDEBUG_PRINT_CODE -DDEBUG_STACK_TRACE"
