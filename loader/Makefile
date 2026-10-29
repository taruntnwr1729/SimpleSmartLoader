#Create lib_simpleloader.so from loader.c

#Provide the command for cleanup
# Create lib_simpleloader.so from loader.c

CC = gcc
CFLAGS = -m32 -fPIC -Wall -Wextra

TARGET = ../bin/lib_simpleloader.so
SRC = loader.c

all: $(TARGET)

$(TARGET): $(SRC) loader.h
	mkdir -p ../bin
	$(CC) $(CFLAGS) -shared -o $(TARGET) $(SRC)

clean:
	rm -f $(TARGET)