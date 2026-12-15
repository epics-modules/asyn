# Hook for EPICS Base (run by ci-scripts in the Base directory after cloning)
#
# Adapt the Linux host build of Base and all modules built against it
# to GCC 15. The flags are set for the Linux host target only:
# cross compilers (RTEMS) may not know them.
# USR_CFLAGS_$(T_A) and USR_CXXFLAGS_$(T_A) are evaluated in CONFIG_ADDONS.
#
# All Base versions:
#   GCC 15 defaults to C23, which older EPICS Base and dependency
#   versions (e.g. lemon.c in the sequencer) do not compile with.
#   Use GNU C17 (the default up to GCC 14).
#
# Base 3.14 only (and the old module versions built against it):
#   C: GCC 14 made some warnings errors (implicit function declarations,
#   int-conversion, incompatible-pointer-types), e.g. in sequencer R2-2-1.
#   -fpermissive makes them warnings again, as they were up to GCC 13.
#   C++: GCC 15 reports errors in uninstantiated template code, which
#   breaks building Base 3.14 (tsSLList.h).

import re

with open('configure/CONFIG_BASE_VERSION') as f:
    base_3_14 = re.search(r'^\s*BASE_3_14\s*=\s*YES\b', f.read(), re.M) is not None

with open('configure/CONFIG_SITE', 'a') as f:
    f.write('\nUSR_CFLAGS_linux-x86_64 += -std=gnu17\n')
    if base_3_14:
        f.write('USR_CFLAGS_linux-x86_64 += -fpermissive\n')
        f.write('USR_CXXFLAGS_linux-x86_64 += -Wno-template-body\n')
