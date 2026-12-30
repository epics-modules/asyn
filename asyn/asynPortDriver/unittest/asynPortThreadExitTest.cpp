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
    epicsEvent starting, start, active, release, exited, deviceDone;
    epicsMutex lock;
    unsigned exitCount, shutdownCount, rootShutdowns, deviceShutdowns;
    unsigned driverShutdowns, driverDestructions;
    State() : exitCount(0), shutdownCount(0), rootShutdowns(0), deviceShutdowns(0),
        driverShutdowns(0), driverDestructions(0) {}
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

void deviceProcess(asynUser *)
{
    state->deviceDone.signal();
}

void deviceException(asynUser *user, asynException why)
{
    if (why != asynExceptionShutdown) return;
    int addr;
    pasynManager->getAddr(user, &addr);
    if (addr < 0) ++state->rootShutdowns;
    else ++state->deviceShutdowns;
}

class MultiDriver : public asynPortDriver {
public:
    explicit MultiDriver(const char *name)
        : asynPortDriver(name, 2, asynInt32Mask, asynInt32Mask,
            ASYN_CANBLOCK | ASYN_DESTRUCTIBLE, 1, 0, 0) {}
    virtual void shutdownPortDriver()
    {
        ++state->driverShutdowns;
        asynPortDriver::shutdownPortDriver();
    }
    virtual ~MultiDriver() { ++state->driverDestructions; }
};

void createDriver(const char *name, int maxAddr = 1)
{
    if (maxAddr > 1) {
        new MultiDriver(name);
        return;
    }
    new asynPortDriver(name, maxAddr, asynInt32Mask, asynInt32Mask,
        ASYN_CANBLOCK | ASYN_DESTRUCTIBLE, 1, 0, 0);
}

} // namespace

MAIN(asynPortThreadExitTest)
{
    testPlan(40);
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
        createDriver(name, i == 0 ? 2 : 1);
    }
    // Device zero may already be defunct before exit. Its repeated shutdown
    // must not prevent the hook from shutting down the shared port as well.
    const char *multi = "wdExitDevices";
    require(pasynManager->registerPort(multi,
        ASYN_CANBLOCK | ASYN_DESTRUCTIBLE | ASYN_MULTIDEVICE, 0, 0, 0) == asynSuccess,
        "Register multi-device port for exit cleanup");
    asynUser *devices[3];
    for (int i = 0; i < 3; ++i) {
        devices[i] = pasynManager->createAsynUser(deviceProcess, 0);
        require(pasynManager->connectDevice(devices[i], multi, i-1) == asynSuccess,
            "Connect whole-port/device exit user");
        require(pasynManager->exceptionConnect(devices[i]) == asynSuccess,
            "Mark whole port/device connected");
    }
    require(pasynManager->exceptionCallbackAdd(devices[0], deviceException) == asynSuccess,
        "Observe whole-port shutdown");
    require(pasynManager->exceptionCallbackAdd(devices[1], deviceException) == asynSuccess,
        "Observe device-zero shutdown");
    require(pasynManager->shutdownPort(devices[1]) == asynSuccess,
        "Shut down device zero before exit");
    require(s.deviceShutdowns == 1, "One device-zero shutdown notification");
    require(pasynManager->queueRequest(devices[2], asynQueuePriorityLow, 0) == asynSuccess,
        "Other device can still queue before process exit");
    require(s.deviceDone.wait(5.0), "Other device callback completes before exit");
    epicsExitCallAtExits();
    unsigned exited;
    while (true) {
        {
            epicsGuard<epicsMutex> guard(s.lock);
            exited = s.exitCount;
        }
        if (exited == 8) break;
        if (!s.exited.wait(5.0)) testAbort("Port workers did not exit");
    }
    require(exited == 8, "Single-device and multi-device workers all exit");
    require(s.driverShutdowns == 1, "Multi-device driver receives its device-zero shutdown");
    require(s.driverDestructions == 1, "Multi-device driver is deleted before exit cleanup returns");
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
    require(s.rootShutdowns == 1, "Exit cleanup shuts down the whole multi-device port");
    require(s.deviceShutdowns == 1, "Exit cleanup does not repeat device-zero notification");
    require(pasynManager->queueRequest(devices[2], asynQueuePriorityLow, 0) == asynDisabled,
        "Whole-port exit cleanup rejects other-device requests");
    require(pasynManager->shutdownPort(devices[0]) == asynSuccess,
        "Repeated whole-port shutdown after exit cleanup");
    require(s.rootShutdowns == 1, "Whole-port shutdown notification is not repeated");
    for (int i = 0; i < 2; ++i)
        require(pasynManager->exceptionCallbackRemove(devices[i]) == asynSuccess,
            "Remove late whole-port/device observer");
    for (int i = 0; i < 3; ++i)
        require(pasynManager->freeAsynUser(devices[i]) == asynSuccess,
            "Free late whole-port/device user");
    return testDone();
}
