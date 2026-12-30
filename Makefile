# BOT-29 Telemetry Kit lite - plain make, plain cc, no libraries.
CC      ?= cc
CFLAGS  ?= -O2
STD     := -std=c99 -Wall -Wextra -pedantic
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE

SRC := src/main.c src/collect.c src/demo.c src/render.c
OBJ := $(SRC:.c=.o)
BIN := bot29

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(CFLAGS) $(STD) -o $@ $(OBJ) -lm

src/%.o: src/%.c src/bot29.h src/render.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(STD) -c -o $@ $<

clean:
	rm -f $(OBJ) $(BIN)

.PHONY: all clean
