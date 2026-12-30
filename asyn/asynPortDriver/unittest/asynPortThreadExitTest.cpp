/* Distributed under the EPICS license. See LICENSE in the asyn distribution. */

#include <string.h>

#include <epicsEvent.h>
#include <epicsExit.h>
#include <epicsGuard.h>
#include <epicsMutex.h>
#include <epicsThread.h>
#include <epicsUnitTest.h>
#include <taskwd.h>
#include <testMain.h>

#include <asynPortDriver.h>

namespace {

struct State {
    epicsEvent starting, start, active, release, exited;
    epicsMutex lock;
    unsigned exitCount, shutdownCount;
    State() : exitCount(0), shutdownCount(0) {}
};
State *state;

void require(bool ok, const char *what)
{
    if (!testOk(ok, "%s", what)) testAbort("Cannot continue: %s", what);
}

void threadExited(void *)
{
    epicsGuard<epicsMutex> guard(state->lock);
    ++state->exitCount;
    state->exited.signal();
}

void starting(epicsThreadId tid)
{
    char name[40];
    epicsThreadGetName(tid, name, sizeof(name));
    if (strncmp(name, "wdExit", 6)) return;
    epicsAtThreadExit(threadExited, 0);
    if (!strcmp(name, "wdExitActive")) {
        // Force registerPort's exit hook to be installed before the first
        // worker can initialize taskwd. This exposes lazy-init exit ordering.
        state->starting.signal();
        state->start.wait();
    }
}

void process(asynUser *)
{
    state->active.signal();
    state->release.wait();
}

void exception(asynUser *, asynException why)
{
    if (why != asynExceptionShutdown) return;
    ++state->shutdownCount;
    state->release.signal();
}

void createDriver(const char *name)
{
    new asynPortDriver(name, 1, asynInt32Mask, asynInt32Mask,
        ASYN_CANBLOCK | ASYN_DESTRUCTIBLE, 1, 0, 0);
}

} // namespace

MAIN(asynPortThreadExitTest)
{
    testPlan(15);
    // This startup hook belongs to the standalone process. Keep its state
    // alive until process termination, including any later Base exit hooks.
    static State s;
    state = &s;
    require(epicsThreadHookAdd(starting) == 0, "Install worker startup/exit hooks");
    // Do not initialize taskwd in the test before creating this port.
    createDriver("wdExitActive");
    require(s.starting.wait(5.0), "First worker held before its entry function");
    asynUser *user = pasynManager->createAsynUser(process, 0);
    require(pasynManager->connectDevice(user, "wdExitActive", 0) == asynSuccess, "Connect active exit user");
    require(pasynManager->exceptionCallbackAdd(user, exception) == asynSuccess, "Release active callback on shutdown notification");
    s.start.signal();
    require(pasynManager->waitConnect(user, 5.0) == asynSuccess, "Wait for port connection");
    require(pasynManager->queueRequest(user, asynQueuePriorityLow, 0) == asynSuccess, "Queue active exit callback");
    require(s.active.wait(5.0), "Callback active before process exit cleanup");
    // Include ports whose workers have never processed a request.
    for (int i = 0; i < 6; ++i) {
        char name[40];
        epicsSnprintf(name, sizeof(name), "wdExitFresh%d", i);
        createDriver(name);
    }
    epicsExitCallAtExits();
    unsigned exited;
    while (true) {
        {
            epicsGuard<epicsMutex> guard(s.lock);
            exited = s.exitCount;
        }
        if (exited == 7) break;
        if (!s.exited.wait(5.0)) testAbort("Port workers did not exit");
    }
    require(exited == 7, "Active and fresh workers all exit");
    require(s.shutdownCount == 1, "Exit cleanup delivers one shutdown notification");
    taskwdShow(1);
    epicsExitCallAtExits();
    require(s.shutdownCount == 1, "Repeated exit cleanup is harmless");
    require(pasynManager->shutdownPort(user) == asynSuccess, "Repeated manager shutdown after exit cleanup");
    require(pasynManager->exceptionCallbackRemove(user) == asynSuccess, "Remove late shutdown observer");
    int queued;
    require(pasynManager->cancelRequest(user, &queued) == asynSuccess, "Finish exit callback");
    require(pasynManager->disconnect(user) == asynSuccess, "Late disconnect after process exit cleanup");
    require(pasynManager->freeAsynUser(user) == asynSuccess, "Free late user after process exit cleanup");
    return testDone();
}
