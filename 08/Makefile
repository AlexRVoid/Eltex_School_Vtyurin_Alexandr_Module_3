CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -pedantic -D_DEFAULT_SOURCE -g
TARGET = udp_sniffer

SRCS = main.c raw_sniffer.c report.c
OBJS = $(SRCS:.c=.o)

.PHONY: all clean fclean re

# Основная цель
all: $(TARGET)

# Линковка исполняемого файла и автоматическое удаление .o файлов сразу после сборки
$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $(TARGET)
	@echo "Удаление промежуточных файлов..."
	rm -f $(OBJS)

# Правило компиляции .c файлов в .o
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

# Ручная очистка объектных файлов (если сборка прервалась с ошибкой)
clean:
	rm -f $(OBJS)

# Полная очистка: удаление объектных файлов и исполняемого бинарника
fclean: clean
	rm -f $(TARGET)

# Полная пересборка с нуля
re: fclean all