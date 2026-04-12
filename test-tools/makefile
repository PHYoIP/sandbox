
# author        Oliver Blaser
# date          12.03.2026
# copyright     GPL-3.0 - Copyright (c) 2026 Oliver Blaser


CC = gcc
CC_BIN = gcc
CC_LINK = gcc
CXX = g++
CXX_BIN = g++
CXX_LINK = g++

COMMON_INC_DIR = ../common/include/common
COMMON_SRC_DIR = ../common/src
UTIL_INC_DIR = ../common/util/util
UTIL_SRC_DIR = ../common/util/util
PROTOCOL_INC_DIR = ../protocol/include/phyoip/protocol

DEFINE_FLAGS = -DCONFIG_LOG_MAX_LEVEL=4
INCLUDE_DIR_FLAGS = -I$(COMMON_INC_DIR)/.. -I$(UTIL_INC_DIR)/.. -I$(PROTOCOL_INC_DIR)/../..

CFLAGS_COMMON = $(INCLUDE_DIR_FLAGS) $(DEFINE_FLAGS) -Wall -Wextra -Werror=format -Werror=overflow -Werror=return-type -Werror=array-bounds -Wdouble-promotion # -Werror=unused-parameter
CFLAGS_CC = $(CFLAGS_COMMON) -Werror=discarded-qualifiers -Werror=implicit -Werror=incompatible-pointer-types -Werror=int-conversion -Werror=pointer-sign
CFLAGS_CXX = $(CFLAGS_COMMON) -Werror=reorder -Werror=switch #-Wno-psabi -Wuseless-cast -Wsuggest-override
LFLAGS = 

COMMON_HEADERS = $(COMMON_INC_DIR)/ansi-esc.h $(COMMON_INC_DIR)/log.h $(COMMON_INC_DIR)/socket.h $(COMMON_INC_DIR)/packet.h $(COMMON_INC_DIR)/string.h $(COMMON_INC_DIR)/thread.h $(COMMON_INC_DIR)/windows.h $(COMMON_INC_DIR)/winsock.h
COMMON_OBJS = _common_ansi-esc.o _common_socket.o _common_packet.o _common_string.o

UTIL_HEADERS = $(UTIL_INC_DIR)/macros.h $(UTIL_INC_DIR)/time.h
UTIL_OBJS = _util_time.o

OBJS = $(COMMON_OBJS) $(UTIL_OBJS)
EXES = random-client.bin

FILES_TO_CLEAN = $(OBJS) $(EXES)



all: $(EXES)

clean:
	rm $(FILES_TO_CLEAN)



random-client.bin: $(OBJS) random-client.cpp
	$(CXX_BIN) -o random-client.bin $(CFLAGS_CXX) $(LFLAGS) random-client.cpp $(OBJS)



_common_ansi-esc.o: $(COMMON_SRC_DIR)/ansi-esc.cpp $(COMMON_HEADERS)
	$(CXX) -o _common_ansi-esc.o -c $(CFLAGS_CXX) $(COMMON_SRC_DIR)/ansi-esc.cpp

_common_socket.o: $(COMMON_SRC_DIR)/socket.cpp $(COMMON_HEADERS)
	$(CXX) -o _common_socket.o -c $(CFLAGS_CXX) $(COMMON_SRC_DIR)/socket.cpp

_common_packet.o: $(COMMON_SRC_DIR)/packet.cpp $(COMMON_HEADERS)
	$(CXX) -o _common_packet.o -c $(CFLAGS_CXX) $(COMMON_SRC_DIR)/packet.cpp

_common_string.o: $(COMMON_SRC_DIR)/string.cpp $(COMMON_HEADERS)
	$(CXX) -o _common_string.o -c $(CFLAGS_CXX) $(COMMON_SRC_DIR)/string.cpp



_util_time.o: $(UTIL_SRC_DIR)/time.c $(UTIL_HEADERS)
	$(CC) -o _util_time.o -c $(CFLAGS_CC) $(UTIL_SRC_DIR)/time.c
