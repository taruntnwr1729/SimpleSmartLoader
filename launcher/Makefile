#Compile the launch.c by linking it with the lib_simpleloader.so

#Provide the command for cleanup
# Create launch executable from launch.c

CC = gcc
CFLAGS = -m32 -Wall -Wextra -I../loader

TARGET = ../bin/launch
SRC = launch.c

all: $(TARGET)

$(TARGET): $(SRC) ../loader/loader.h ../bin/lib_simpleloader.so
	mkdir -p ../bin
	$(CC) $(CFLAGS) -o $(TARGET) $(SRC) -L../bin -l_simpleloader -Wl,-rpath,'$$ORIGIN'

clean:
	rm -f $(TARGET)
