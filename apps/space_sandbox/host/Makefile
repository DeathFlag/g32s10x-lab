# Host regression build for the space sandbox.
#
#   make          compile and run every test
#   make clean
#
# Needs only a C11 compiler. No SDK, no board.
#
# -lm note: on Linux/WSL pass LIBS=-lm. The MSVC toolchain that clang defaults
# to on Windows has no m.lib; the math symbols live in the CRT there.
#
# APP_SRC picks the layout: in this repository the sources sit one level up
# (apps/space_sandbox/); after syncing into the SDK they are also one level up
# (app/space_sandbox/). Same relative path either way.

CC      ?= clang
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter
LIBS    ?=
APP_SRC := ..

SIM     := $(APP_SRC)/sandbox_sim.c $(APP_SRC)/sandbox_surface.c $(APP_SRC)/sandbox_texture.c
RENDER  := $(APP_SRC)/sandbox_render.c $(APP_SRC)/sandbox_effects.c
RAY     := $(APP_SRC)/sandbox_ray.c
TEXTURE := $(APP_SRC)/sandbox_texture.c
DRAW    := $(APP_SRC)/sandbox_draw.c
VIEW    := $(APP_SRC)/sandbox_view.c
SPARKS  := $(APP_SRC)/sandbox_sparks.c
ORBIT   := $(APP_SRC)/sandbox_orbit.c
UI      := $(APP_SRC)/sandbox_ui.c
SAVER   := $(APP_SRC)/sandbox_saver.c

HDRS := $(APP_SRC)/sandbox_sim.h $(APP_SRC)/sandbox_render.h \
        $(APP_SRC)/sandbox_ray.h $(APP_SRC)/sandbox_texture.h \
        $(APP_SRC)/sandbox_draw.h $(APP_SRC)/sandbox_view.h \
        $(APP_SRC)/sandbox_sparks.h $(APP_SRC)/sandbox_raster.h \
        $(APP_SRC)/sandbox_orbit.h $(APP_SRC)/sandbox_ui.h $(APP_SRC)/sandbox_saver.h \
        $(APP_SRC)/sandbox_surface.h $(APP_SRC)/assets/planet_crust.h

SIM_TESTS    := test_sandbox_sim test_accretion test_time test_precision \
                test_impact test_scene test_destruction test_temperature test_surface
RENDER_TESTS := test_render test_textured_render test_ray test_view test_sparks test_texture test_celestial
DRAW_TESTS   := test_draw test_ui test_orbit
TESTS        := $(SIM_TESTS) $(RENDER_TESTS) $(DRAW_TESTS) test_saver test_contacts

all: run

build/test_sandbox_sim build/test_accretion build/test_time \
build/test_precision build/test_impact build/test_scene \
build/test_destruction build/test_temperature build/test_surface: build/%: %.c $(SIM) $(VIEW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< $(SIM) $(VIEW) $(LIBS)

build/test_render: test_render.c $(SIM) $(RENDER) $(VIEW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_render.c \
		$(SIM) $(RENDER) $(VIEW) $(LIBS)

build/test_textured_render: test_textured_render.c $(SIM) $(RENDER) $(VIEW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_textured_render.c \
		$(SIM) $(RENDER) $(VIEW) $(LIBS)

build/test_ray: test_ray.c $(SIM) $(RENDER) $(RAY) $(VIEW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_ray.c \
		$(SIM) $(RENDER) $(RAY) $(VIEW) $(LIBS)

build/test_view: test_view.c $(SIM) $(RENDER) $(VIEW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_view.c \
		$(SIM) $(RENDER) $(VIEW) $(LIBS)

build/test_sparks build/test_contacts: build/%: %.c $(SIM) $(SPARKS) $(VIEW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< \
		$(SIM) $(SPARKS) $(VIEW) $(LIBS)

build/test_texture: test_texture.c $(TEXTURE) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< $(TEXTURE) $(LIBS)

build/test_celestial: test_celestial.c $(SIM) $(VIEW) $(RENDER) $(SPARKS) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< $(SIM) $(VIEW) $(RENDER) $(SPARKS) $(LIBS)

build/test_saver: test_saver.c $(SAVER) $(SIM) $(VIEW) $(RENDER) $(SPARKS) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< $(SAVER) $(SIM) $(VIEW) $(RENDER) $(SPARKS) $(LIBS)

build/test_ui: test_ui.c $(UI) $(ORBIT) $(SIM) $(VIEW) $(DRAW) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< $(UI) $(ORBIT) $(SIM) $(VIEW) $(DRAW) $(LIBS)

build/test_orbit: test_orbit.c $(ORBIT) $(SIM) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ $< $(ORBIT) $(SIM) $(LIBS)

build/test_draw: test_draw.c $(DRAW) $(APP_SRC)/sandbox_draw.h
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(APP_SRC) -o $@ test_draw.c $(DRAW) $(LIBS)

run: $(addprefix build/,$(TESTS))
	@for t in $(TESTS); do ./build/$$t || exit 1; done

clean:
	rm -rf build

.PHONY: all run clean
