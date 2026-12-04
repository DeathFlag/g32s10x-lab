# 主机测试构建：用同一份可移植 C 在 PC 上跑固定回归。
#
#   make            # 编译并运行
#   make clean
#
# 编译器只需要 gcc/clang + libm，不依赖 SDK。

CC      ?= cc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wno-unused-parameter -D_DEFAULT_SOURCE
# 本地仓库里源码在 ../app/plant_life，同步到 SDK 后源码就在上一级。
# 用「哪个目录里真的有 plant_sim.c」来选，避免两处布局不一致。
APP_SRC ?= $(if $(wildcard ../app/plant_life/plant_sim.c),../app/plant_life,..)
SRCS    := $(APP_SRC)/plant_sim.c $(APP_SRC)/soil_field.c $(APP_SRC)/world.c $(APP_SRC)/life_sim.c $(APP_SRC)/life_lenia.c $(APP_SRC)/life_aie.c
HEADERS := $(APP_SRC)/plant_sim.h $(APP_SRC)/soil_field.h $(APP_SRC)/world.h $(APP_SRC)/life_sim.h $(APP_SRC)/life_lenia.h $(APP_SRC)/life_aie.h

all: run

build/test_plant_life: test_plant_life.c $(SRCS) $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_plant_life.c $(SRCS) -lm

build/test_world_store: test_world_store.c $(SRCS) $(HEADERS) $(APP_SRC)/garden_store.c $(APP_SRC)/garden_store.h
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_world_store.c $(SRCS) $(APP_SRC)/garden_store.c -lm

build/test_replay: test_replay.c $(SRCS) $(HEADERS) $(APP_SRC)/garden_bench.c $(APP_SRC)/garden_bench.h
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_replay.c $(SRCS) $(APP_SRC)/garden_bench.c -lm

build/test_showcase: test_showcase.c $(SRCS) $(HEADERS) $(APP_SRC)/garden_showcase.c $(APP_SRC)/garden_showcase.h
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_showcase.c $(SRCS) $(APP_SRC)/garden_showcase.c -lm

run: build/test_plant_life build/test_world_store build/test_replay build/test_showcase
	./build/test_plant_life
	./build/test_world_store
	./build/test_replay
	./build/test_showcase

clean:
	rm -rf build

.PHONY: all run clean
