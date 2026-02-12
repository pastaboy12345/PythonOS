#ifndef MICROPY_INCLUDED_MPCONFIGPORT_H
#define MICROPY_INCLUDED_MPCONFIGPORT_H

// Keep configuration intentionally small for early kernel bring-up.
#define MICROPY_CONFIG_ROM_LEVEL                (MICROPY_CONFIG_ROM_LEVEL_MINIMUM)

#define MICROPY_ENABLE_COMPILER                 (1)
#define MICROPY_ENABLE_GC                       (0)
#define MICROPY_HELPER_REPL                     (1)
#define MICROPY_PY_BUILTINS_INPUT               (1)
#define MICROPY_PY_BUILTINS_SLICE               (1)
#define MICROPY_REPL_AUTO_INDENT                (0)
#define MICROPY_REPL_EVENT_DRIVEN               (0)
#define MICROPY_KBD_EXCEPTION                   (0)

#define MICROPY_ENABLE_EXTERNAL_IMPORT          (0)
#define MICROPY_MODULE_FROZEN_MPY               (0)
#define MICROPY_MODULE_FROZEN_STR               (0)
#define MICROPY_VFS                             (0)
#define MICROPY_PERSISTENT_CODE_LOAD            (0)
#define MICROPY_READER_POSIX                    (0)

#define MICROPY_PY_SYS                          (0)
#define MICROPY_PY_OS                           (0)

#define MICROPY_ALLOC_PATH_MAX                  (64)

#define MICROPY_NLR_X64                         (1)

typedef long mp_off_t;

#include <alloca.h>

#define MICROPY_HW_BOARD_NAME "PythonOS"
#define MICROPY_HW_MCU_NAME "x86_64"

#define MICROPY_HEAP_SIZE                       (256 * 1024)

#define MICROPY_HAL_HAS_VT100                   (1)

#define MP_STATE_PORT MP_STATE_VM

#endif
