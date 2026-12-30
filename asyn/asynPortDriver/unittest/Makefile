#*************************************************************************
# Copyright (c) 2006 The University of Chicago, as Operator of Argonne
#     National Laboratory.
# Copyright (c) 2002 The Regents of the University of California, as
#     Operator of Los Alamos National Laboratory.
# EPICS BASE is distributed subject to a Software License Agreement found
# in file LICENSE that is included with this distribution.
#*************************************************************************
TOP=../../..

include $(TOP)/configure/CONFIG

USR_CFLAGS += -DUSE_TYPED_RSET -DUSE_TYPED_DSET -DUSE_TYPED_DRVET
USR_CXXFLAGS += -DUSE_TYPED_RSET -DUSE_TYPED_DSET -DUSE_TYPED_DRVET

PROD_LIBS += asyn
ifeq ($(EPICS_LIBCOM_ONLY),YES)
  PROD_LIBS += Com
  USR_CXXFLAGS += -DEPICS_LIBCOM_ONLY
  USR_CFLAGS   += -DEPICS_LIBCOM_ONLY
else
  PROD_LIBS += $(EPICS_BASE_IOC_LIBS)
endif

#Tests for the parameters
#TESTPROD_HOST += ParamValTest
#ParamValTest_SRCS += ParamValTest.cpp
#TESTS += ParamValTest

#tests for the paramList
#TESTPROD_HOST += ParamListTest
#asynParamListTest_SRCS += ParamListTest.cpp
#TESTS += ParamListTest

#tests for asynPortDriver
TESTPROD_HOST += asynPortDriverTest
asynPortDriverTest_SRCS += asynPortDriverTest.cpp
testHarness_SRCS += asynPortDriverTest.cpp
TESTS += asynPortDriverTest

# These tests call process exit hooks, so keep them out of the IOC test harness.
# taskwdMonitor was added in Base 3.14.10.
PORT_THREAD_TESTS = asynPortThreadTest
ifeq ($(EPICS_VERSION).$(EPICS_REVISION),3.14)
ifneq ($(filter $(EPICS_MODIFICATION),0 1 2 3 4 5 6 7 8 9),)
PORT_THREAD_TESTS =
endif
endif
# Startup thread hooks used by the exit-order test require Base 3.15 or later.
ifneq ($(EPICS_VERSION).$(EPICS_REVISION),3.14)
PORT_THREAD_TESTS += asynPortThreadExitTest
endif
TESTPROD_HOST += $(PORT_THREAD_TESTS)
asynPortThreadTest_SRCS += asynPortThreadTest.cpp
asynPortThreadExitTest_SRCS += asynPortThreadExitTest.cpp
TESTS += $(PORT_THREAD_TESTS)


# The testHarness runs all the test programs in a known working order.
testHarness_SRCS += asynRunPortDriverTests.c

asynPortDriverTestHarness_SRCS += $(testHarness_SRCS)
asynPortDriverTestHarness_SRCS_RTEMS += rtemsTestHarness.c

PROD_vxWorks = asynPortDriverTestHarness
PROD_RTEMS += asynPortDriverTestHarness

TESTSPEC_vxWorks = asynPortDriverTestHarness.munch; asynRunPortDriverTests
TESTSPEC_RTEMS = asynPortDriverTestHarness.boot; asynRunPortDriverTests


TESTSCRIPTS_HOST += $(TESTS:%=%.t)
ifneq ($(filter $(T_A),$(CROSS_COMPILER_RUNTEST_ARCHS)),)
TESTPROD = $(TESTPROD_HOST)
TESTSCRIPTS += $(TESTS:%=%.t)
endif

include $(TOP)/configure/RULES
