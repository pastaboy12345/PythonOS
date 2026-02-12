MICROPY_TOP ?= /home/william/micropython
include $(MICROPY_TOP)/py/mkenv.mk

PYTHON = python3 python_wrapper.py

QSTR_DEFS = qstrdefsport.h
MICROPY_ROM_TEXT_COMPRESSION ?= 0

include $(TOP)/py/py.mk

CROSS_COMPILE :=

INC += -I.
INC += -I$(TOP)
INC += -I$(BUILD)
INC += -I../src

CFLAGS += $(INC) -std=gnu11 -Wall -Wextra
CFLAGS += -Os -DNDEBUG
CFLAGS += -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0
CFLAGS += -ffreestanding -fno-stack-protector -fno-pic -m64 -mno-red-zone
CFLAGS += -fdata-sections -ffunction-sections

CSUPEROPT = -O2

SRC_C = \
	mp_port.c \
	shared/libc/printf.c \
	shared/libc/string0.c \
	shared/libc/__errno.c \
	shared/readline/readline.c \
	shared/runtime/pyexec.c \
	shared/runtime/stdout_helpers.c

SRC_QSTR += mp_port.c shared/readline/readline.c shared/runtime/pyexec.c

OBJ += $(PY_CORE_O)
OBJ += $(addprefix $(BUILD)/, $(SRC_C:.c=.o))

PY_EMBED_HEADER := $(BUILD)/generated_py_sources.h
PY_EMBED_SCRIPT := embed_py.py
PY_EMBED_FILES := colorlib.py shell.py desktop.py image_viewer.py

all: lib

$(PY_EMBED_HEADER): $(PY_EMBED_SCRIPT) $(PY_EMBED_FILES)
	mkdir -p $(BUILD)
	$(PYTHON) $(PY_EMBED_SCRIPT) $@ \
		py_colorlib_source=colorlib.py \
		py_shell_source=shell.py \
		py_desktop_source=desktop.py \
		py_image_viewer_source=image_viewer.py

$(BUILD)/mp_port.o: $(PY_EMBED_HEADER)

include $(TOP)/py/mkrules.mk
