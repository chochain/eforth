# Detect OS and environment
UNAME_S   := $(shell uname -s 2>/dev/null)
IS_TERMUX := $(findstring com.termux,$(PREFIX))
# Optional cooperative multitasking toggle: make EXTRA=-DCOOP
EXTRA     := -DCOOP

$(info [DEBUG] UNAME_S   = $(UNAME_S))
$(info [DEBUG] IS_TERMUX = $(IS_TERMUX))
$(info [DEBUG] EXTRA     = $(EXTRA))

EM = em++
EM_FLAG = -std=c++17 -O2 \
          -pthread -s USE_PTHREADS=1 \
          -s PTHREAD_POOL_SIZE='navigator.hardwareConcurrency'

# Common flags across all native builds
CC = g++
CC_FLAG0 = -std=gnu++17 -g -O2 -Wall -pthread \
           -DE4_TRAMP=0 -DE4_NOS=0 -DE4_RTOP=1 \
           -fomit-frame-pointer -fno-stack-protector \
           -ffast-math -funroll-loops

CC_FLAG0 += $(EXTRA)

# Platform-specific compiler & PIE/XT0 tuning
ifneq ($(IS_TERMUX),)
  # Android / Termux (Clang, requires PIE, uses register-pinned XT0)
  CC      ?= clang++
  CC_FLAG  = $(CC_FLAG0) -DXT0_U32=0 -fPIE -pie
else ifeq ($(UNAME_S),Linux)
  # Desktop Linux (GCC/Clang, -no-pie + XT0_U32=1 for max 39ms speed)
  CC      ?= g++
  CC_FLAG  = $(CC_FLAG0) -DXT0_U32=1 -fno-pie -no-pie \
             -fcf-protection=none -fno-stack-check -march=native
else
  # Windows / macOS (Clang/GCC, standard PIE)
  CC      ?= clang++
  CC_FLAG  = $(CC_FLAG0) -DXT0_U32=0 -fPIE
endif

OBJS = \
	src/ceforth.o \
	src/ceforth_sys.o \
	src/ceforth_task.o

OBJS_50X = \
	orig/50x/ceforth.o \
	orig/50x/ceforth_sys.o \
	orig/50x/ceforth_task.o

OBJS_60X = \
	orig/60x/ceforth.o \
	orig/60x/ceforth_sys.o \
	orig/60x/ceforth_task.o \
	orig/60x/ceforth_coop.o

exe: tests/eforth

mqtt: tests/eforth_mqtt_dev tests/eforth_mqtt_ctl

50x: tests/ceforth50x

60x: tests/ceforth60x

wasm: tests/eforth.js

all: exe 60x wasm

%.o: %.cpp
	$(CC) $(CC_FLAG) -Isrc -c -o $@ $<

%.o: %.c
	$(CC) $(CC_FLAG) -Isrc -c -o $@ $<

tests/eforth: platform/main50x.o $(OBJS)
	$(CC) $(CC_FLAG) -o $@ $^

tests/eforth_mqtt_dev: platform/mqtt.o platform/main_mqtt_dev.o $(OBJS)
	$(CC) -o $@ $^ -lpaho-mqtt3a

tests/eforth_mqtt_ctl: platform/mqtt.o platform/main_mqtt_ctl.o
	$(CC) -o $@ $^ -lpaho-mqtt3a

debug: tests/eforth
	/bin/valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes $^

tests/ceforth50x: platform/main50x.o $(OBJS_50X)
	$(CC) $(CC_FLAG) -o $@ $^

tests/ceforth60x: platform/main.o $(OBJS_60X)
	$(CC) $(CC_FLAG) -o $@ $^

debug60: tests/ceforth60x
	/bin/valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes $^

tests/eforth.js: platform/wasm.cpp src/ceforth.cpp src/ceforth_sys.cpp src/ceforth_task.cpp
	cp platform/eforth_vm0.js platform/eforth.html tests
	$(EM) $(EM_FLAG) -Isrc -o $@ $^ \
	  -sEXPORTED_FUNCTIONS=_main,_forth \
	  -sEXPORTED_RUNTIME_METHODS=cwrap

clean:
	rm platform/*.o $(FLST) $(OBJS_60X) $(OBJS) 


