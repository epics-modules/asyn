/* Distributed under the EPICS license. See LICENSE in the asyn distribution. */

#include <stdio.h>
#include <string.h>
#include <vector>

#include <epicsEvent.h>
#include <epicsExit.h>
#include <epicsThread.h>
#include <epicsUnitTest.h>
#include <taskwd.h>
#include <testMain.h>

#include <asynPortDriver.h>
#include <asynPortClient.h>

namespace {

void require(bool ok, const char *what)
{
    if (!testOk(ok, "%s", what)) testAbort("Cannot continue: %s", what);
}

/* Monitor callbacks run under taskwd's monitor lock. Deleting the monitor
 * synchronizes with their return before the events below are destroyed. */
struct Watch {
    const char *name;
    epicsEvent inserted, removed;
    unsigned insertCount, removeCount;
    bool removedBySelf;
    static const taskwdMonitor funcs;

    explicit Watch(const char *n)
        : name(n), insertCount(0), removeCount(0), removedBySelf(false)
    { taskwdMonitorAdd(&funcs, this); }
    ~Watch() { taskwdMonitorDel(&funcs, this); }

    static bool matches(Watch *w, epicsThreadId tid)
    {
        char name[80];
        epicsThreadGetName(tid, name, sizeof(name));
        return strcmp(name, w->name) == 0;
    }
    static void insert(void *raw, epicsThreadId tid)
    {
        Watch *w = static_cast<Watch *>(raw);
        if (!matches(w, tid)) return;
        ++w->insertCount;
        w->inserted.signal();
    }
    static void remove(void *raw, epicsThreadId tid)
    {
        Watch *w = static_cast<Watch *>(raw);
        if (!matches(w, tid)) return;
        ++w->removeCount;
        w->removedBySelf = tid == epicsThreadGetIdSelf();
        w->removed.signal();
    }
};
const taskwdMonitor Watch::funcs = {Watch::insert, 0, Watch::remove};

struct State {
    epicsEvent entered, release, done, timedout;
    bool gated, selfShutdown, freeSelf;
    asynStatus shutdownStatus, freeStatus;
    unsigned shutdowns;
    std::vector<int> order;
    State() : gated(false), selfShutdown(false), freeSelf(false),
        shutdownStatus(asynError), freeStatus(asynError), shutdowns(0) {}
};

void process(asynUser *user)
{
    State *s = static_cast<State *>(user->userPvt);
    int reason = user->reason;
    if (s->gated) {
        s->entered.signal();
        s->release.wait();
    }
    if (s->selfShutdown) s->shutdownStatus = pasynManager->shutdownPort(user);
    if (s->freeSelf) s->freeStatus = pasynManager->freeAsynUser(user);
    s->order.push_back(reason);
    s->done.signal();
}

void timeout(asynUser *user)
{
    static_cast<State *>(user->userPvt)->timedout.signal();
}

void exception(asynUser *user, asynException why)
{
    if (why == asynExceptionShutdown)
        ++static_cast<State *>(user->userPvt)->shutdowns;
}

asynUser *makeUser(const char *name, State& s, int reason = 0)
{
    asynUser *user = pasynManager->createAsynUser(process, timeout);
    user->userPvt = &s;
    user->reason = reason;
    require(pasynManager->connectDevice(user, name, 0) == asynSuccess, "Connect test user");
    require(pasynManager->waitConnect(user, 5.0) == asynSuccess, "Wait for port connection");
    return user;
}

void freeUser(asynUser *user)
{
    int queued;
    // Also synchronizes with the active callback's manager epilogue.
    require(pasynManager->cancelRequest(user, &queued) == asynSuccess, "Cancel or finish callback");
    require(pasynManager->freeAsynUser(user) == asynSuccess, "Free test user");
}

asynPortDriver *makeDriver(const char *name)
{
    asynPortDriver *driver = new asynPortDriver(name, 1,
        asynInt32Mask | asynDrvUserMask, asynInt32Mask,
        ASYN_CANBLOCK | ASYN_DESTRUCTIBLE, 1, 0, 0);
    int param;
    driver->createParam("value", asynParamInt32, &param);
    driver->setIntegerParam(param, 42);
    return driver;
}

void checkRemoved(Watch& watch)
{
    require(watch.removed.wait(5.0), "Defunct port worker removes its watchdog registration");
    require(watch.removedBySelf, "Worker unregisters itself at retirement");
    require(watch.insertCount == 1 && watch.removeCount == 1, "One insert and one remove");
}

void testIdle(const char *name, int mode)
{
    testDiag("Idle shutdown %s, mode %d", name, mode);
    Watch watch(name);
    State s;
    asynPortDriver *driver = makeDriver(name);
    require(watch.inserted.wait(5.0), "Worker registers with watchdog");
    asynUser *user = makeUser(name, s);
    require(pasynManager->queueRequest(user, asynQueuePriorityLow, 0) == asynSuccess, "Queue normal request");
    require(s.done.wait(5.0), "Normal request completes");
    int queued;
    require(pasynManager->cancelRequest(user, &queued) == asynSuccess, "Finish normal request");

    // Disabling is reversible and must not retire the worker.
    require(pasynManager->enable(user, 0) == asynSuccess, "Disable port");
    require(!watch.removed.tryWait(), "Reversible disable keeps watchdog registration");
    require(pasynManager->enable(user, 1) == asynSuccess, "Re-enable port");
    require(pasynManager->queueRequest(user, asynQueuePriorityLow, 0) == asynSuccess, "Queue after re-enable");
    require(s.done.wait(5.0), "Worker still services requests");

    asynUser *late = 0;
    // Keep watchdog coverage independent of the separate drvInfo late-client
    // disconnect fix. These clients still outlive the driver and port worker.
    require(pasynInt32SyncIO->connect(name, 0, &late, 0) == asynSuccess, "Connect late SyncIO client");
    asynInt32Client *client = new asynInt32Client(name, 0);
    if (mode == 0) {
        driver->shutdownPortDriver();
        driver->shutdownPortDriver();
        delete driver;
    } else if (mode == 1) {
        require(pasynManager->shutdownPort(user) == asynSuccess, "Manager shutdown deletes driver");
    } else {
        delete driver; // Exercises the existing fallback shutdown path.
    }
    checkRemoved(watch);
    require(pasynManager->shutdownPort(user) == asynSuccess, "Repeated shutdown succeeds");
    require(pasynManager->queueRequest(user, asynQueuePriorityLow, 0) == asynDisabled, "Defunct port rejects new work");
    require(pasynInt32SyncIO->disconnect(late) == asynSuccess, "Late SyncIO disconnect after worker retirement");
    delete client;
    testPass("Late C++ client destruction after worker retirement");
    freeUser(user);
}

void testActive(bool connectPriority, bool selfShutdown)
{
    const char *name = selfShutdown ? "wdSelf" : connectPriority ? "wdConnect" : "wdActive";
    testDiag("Gated active callback on %s", name);
    Watch watch(name);
    State active, pending, notices;
    active.gated = true;
    active.selfShutdown = selfShutdown;
    makeDriver(name); // The manager's shutdown notification deletes this driver.
    asynUser *user = makeUser(name, active);
    asynUser *control = makeUser(name, notices);
    require(pasynManager->exceptionCallbackAdd(control, exception) == asynSuccess, "Observe shutdown notification");
    require(pasynManager->queueRequest(user, connectPriority ? asynQueuePriorityConnect : asynQueuePriorityLow, 0) == asynSuccess, "Queue gated active request");
    require(active.entered.wait(5.0), "Active callback reaches gate");
    asynUser *normal = makeUser(name, pending);
    asynUser *connect = makeUser(name, pending);
    asynUser *timed = makeUser(name, pending);
    require(pasynManager->queueRequest(normal, asynQueuePriorityLow, 0) == asynSuccess, "Queue pending normal request");
    require(pasynManager->queueRequest(connect, asynQueuePriorityConnect, 0) == asynSuccess, "Queue pending connect request");
    require(pasynManager->queueRequest(timed, asynQueuePriorityMedium, 0.1) == asynSuccess, "Queue timed request behind active callback");
    if (!selfShutdown) {
        require(pasynManager->shutdownPort(control) == asynSuccess, "Shutdown while callback remains active");
        require(notices.shutdowns == 1, "Shutdown notification delivered once");
        require(pasynManager->shutdownPort(control) == asynSuccess, "Repeat active shutdown");
        require(!watch.removed.tryWait(), "Active callback remains watched until it returns");
    }
    active.release.signal();
    checkRemoved(watch);
    require(pending.timedout.wait(5.0), "Pending timeout still completes after shutdown");
    require(active.done.tryWait(), "Active callback completes before worker retirement");
    if (selfShutdown) require(active.shutdownStatus == asynSuccess, "Shutdown from worker callback does not deadlock");
    require(notices.shutdowns == 1, "One shutdown notification after retirement");
    require(pending.order.empty(), "Pending normal/connect callbacks do not run on defunct port");
    int queued = 0;
    require(pasynManager->cancelRequest(normal, &queued) == asynSuccess && queued == 1, "Pending normal request stays cancellable");
    require(pasynManager->cancelRequest(connect, &queued) == asynSuccess && queued == 1, "Pending connect request stays cancellable");
    require(pasynManager->exceptionCallbackRemove(control) == asynSuccess, "Remove shutdown observer");
    freeUser(user);
    freeUser(normal);
    freeUser(connect);
    freeUser(timed);
    freeUser(control);
}

void testQueueOrder()
{
    const char *name = "wdOrder";
    Watch watch(name);
    State active, pending;
    active.gated = true;
    asynPortDriver *driver = makeDriver(name);
    asynUser *user = makeUser(name, active);
    require(pasynManager->queueRequest(user, asynQueuePriorityLow, 0) == asynSuccess, "Start queue ordering gate");
    require(active.entered.wait(5.0), "Queue ordering gate entered");
    asynUser *requests[4];
    for (int i = 0; i < 4; ++i) {
        requests[i] = makeUser(name, pending, i);
        require(pasynManager->queueRequest(requests[i], static_cast<asynQueuePriority>(i), 0) == asynSuccess, "Queue request at each priority");
    }
    active.release.signal();
    // A final low-priority request is a barrier behind the four pending requests.
    State barrier;
    asynUser *last = makeUser(name, barrier);
    require(pasynManager->queueRequest(last, asynQueuePriorityLow, 0) == asynSuccess, "Queue completion barrier");
    require(barrier.done.wait(5.0), "All priority queues drain");
    require(pending.order.size() == 4, "All four queued callbacks ran");
    for (int i = 0; i < 4; ++i)
        require(pending.order[i] == 3-i, "Connect/high/medium/low ordering preserved");
    freeUser(user);
    for (int i = 0; i < 4; ++i) freeUser(requests[i]);
    freeUser(last);
    driver->shutdownPortDriver();
    delete driver;
    checkRemoved(watch);
}

void testSelfFree()
{
    const char *name = "wdSelfFree";
    Watch watch(name);
    State s;
    s.selfShutdown = true;
    s.freeSelf = true;
    makeDriver(name);
    asynUser *user = makeUser(name, s);
    require(pasynManager->queueRequest(user, asynQueuePriorityLow, 0) == asynSuccess, "Queue callback that shuts down and frees its user");
    checkRemoved(watch);
    require(s.done.tryWait(), "Self-free callback returned before retirement");
    require(s.shutdownStatus == asynSuccess, "Self-free callback shut down its port");
    require(s.freeStatus == asynSuccess, "Deferred freeAsynUser completes its normal epilogue");
}

void testDeviceShutdown()
{
    const char *name = "wdDevices";
    Watch watch(name);
    State s;
    // Use a manager-only port to distinguish device shutdown from whole-port
    // shutdown without introducing a driver's own destruction policy.
    require(pasynManager->registerPort(name,
        ASYN_CANBLOCK | ASYN_DESTRUCTIBLE | ASYN_MULTIDEVICE, 0, 0, 0) == asynSuccess,
        "Register multi-device port");
    asynUser *users[3];
    for (int i = 0; i < 3; ++i) {
        users[i] = pasynManager->createAsynUser(process, timeout);
        users[i]->userPvt = &s;
        require(pasynManager->connectDevice(users[i], name, i-1) == asynSuccess, "Connect port/device user");
        require(pasynManager->exceptionConnect(users[i]) == asynSuccess, "Mark port/device connected");
    }
    require(pasynManager->queueRequest(users[2], asynQueuePriorityLow, 0) == asynSuccess, "Queue on second device");
    require(s.done.wait(5.0), "Second device callback runs");
    require(pasynManager->shutdownPort(users[1]) == asynSuccess, "Shut down first device only");
    require(!watch.removed.tryWait(), "Device-only shutdown keeps port worker watched");
    require(pasynManager->queueRequest(users[2], asynQueuePriorityLow, 0) == asynSuccess, "Other device can still queue requests");
    require(s.done.wait(5.0), "Other device still works after device-only shutdown");
    require(pasynManager->shutdownPort(users[0]) == asynSuccess, "Shut down whole port");
    checkRemoved(watch);
    for (int i = 0; i < 3; ++i) freeUser(users[i]);
}

} // namespace

MAIN(asynPortThreadTest)
{
    testPlan(445);
    testQueueOrder();
    for (int i = 0; i < 12; ++i) {
        char name[40];
        epicsSnprintf(name, sizeof(name), "wdLifecycle%d", i);
        testIdle(name, i % 3);
    }
    testActive(false, false);
    testActive(true, false);
    testActive(false, true);
    testSelfFree();
    testDeviceShutdown();
    taskwdShow(1);
    epicsExitCallAtExits();
    epicsExitCallAtExits();
    return testDone();
}
