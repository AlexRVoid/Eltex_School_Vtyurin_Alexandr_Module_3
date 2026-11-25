CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -pedantic -D_XOPEN_SOURCE=700 -g
TARGET = shm_prodcons

SRCS = main.c ipc_sync.c producer.c consumer.c
OBJS = $(SRCS:.c=.o)

.PHONY: all clean fclean re

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $(TARGET)
	rm -f $(OBJS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS)

fclean: clean
	rm -f $(TARGET)

re: fclean all