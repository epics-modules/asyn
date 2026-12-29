/*************************************************************************\
* Copyright (c) 2016 Michael Davidsaver
 * EPICS BASE is distributed subject to a Software License Agreement found
 * in file LICENSE that is included with this distribution.
 \*************************************************************************/

#include <stdexcept>

#include <string.h>

#include <epicsGuard.h>
#include <epicsThread.h>
#include <epicsUnitTest.h>
#include <testMain.h>

#include <asynPortDriver.h>
#include <asynPortClient.h>

// Need interrupt accept from dbAccess.h unless asyn is built with EPICS_LIBCOM_ONLY
#ifdef EPICS_LIBCOM_ONLY
    static int interruptAccept;
#else
    #include <dbAccess.h>
#endif

#ifdef __rtems__
// no test data needed (when running individual CI tests)
const void* epicsRtemsFSImage = 0;
#endif

namespace {

typedef epicsGuard<asynPortDriver> Guard;

epicsInt32 lastint32;
size_t cbcount;

void int32cb(void *userPvt, asynUser *pasynUser, epicsInt32 data)
{
    (void)pasynUser;
    testDiag("int32cb() called with %d", (int)data);
    cbcount++;
    asynInt32Client *client = (asynInt32Client*)userPvt;
    lastint32 = data;
    epicsInt32 other;
    testOk1(client->read(&other)==asynSuccess);
    testOk1(data==other);
    // ensure recursive call doesn't lead to callback loop
    // Don't do this or boom!  There goes the stack
    //testOk1(client->write(data+1));
    testDiag("int32cb() done");
}

static asynPortDriver *instantiateDriver(const char *portName, bool autoDestroy) {
    return new asynPortDriver(portName, 0,
                              asynDrvUserMask|asynInt32Mask,
                              asynInt32Mask,
                              autoDestroy ? ASYN_DESTRUCTIBLE : 0,
                              0, 0,
                              epicsThreadGetStackSize(epicsThreadStackSmall));
}

void testA(asynPortDriver *portA)
{
    int idx1=-1, idx2=-1, sevr, ival;
    const char *name;
    double dval;

    lastint32 = 0;
    cbcount = 0;

    testDiag("Basic parameter creation");

    testOk1(portA->findParam(0, "int32", &idx1)==asynParamNotFound);
    testOk1(portA->getParamName(0, 0, &name)==asynParamBadIndex);
    testOk1(portA->getParamAlarmSeverity(0, &sevr)==asynParamBadIndex);
    testOk1(portA->getParamAlarmStatus(0, &sevr)==asynParamBadIndex);

    testOk1(portA->createParam(0, "int32", asynParamInt32, &idx1)==asynSuccess);

    testOk1(portA->findParam(0, "int32", &idx2)==asynSuccess);
    testOk1(idx1==idx2);
    testOk1(portA->getParamName(0, 0, &name)==asynSuccess);
    testOk1(strcmp(name, "int32")==0);
    testOk1(portA->getParamAlarmSeverity(0, &sevr)==asynSuccess);
    testOk1(sevr==0);
    testOk1(portA->getParamAlarmStatus(0, &sevr)==asynSuccess);
    testOk1(sevr==0);
    testOk1(portA->getDoubleParam(0, idx1, &dval)==asynParamWrongType);
    testOk1(portA->getIntegerParam(0, idx1, &ival)==asynParamUndefined);

    testOk1(portA->createParam(0, "int32", asynParamInt32, &idx2)==asynError);

    testOk1(portA->createParam(0, "int64", asynParamInt64, &idx1)==asynSuccess);
    testOk1(portA->createParam(0, "float64", asynParamFloat64, &idx1)==asynSuccess);
    testOk1(portA->createParam(0, "uint32", asynParamUInt32Digital, &idx1)==asynSuccess);
    testOk1(portA->createParam(0, "y", asynParamInt32, &idx1)==asynSuccess);
    testOk1(portA->createParam(0, "z", asynParamFloat64, &idx1)==asynSuccess);
    // this is the 6th parameter
    testOk1(portA->createParam(0, "more", asynParamFloat64, &idx1)==asynSuccess);

    testOk1(portA->findParam(0, "more", &idx2)==asynSuccess);
    // this is a string parameter
    testOk1(portA->createParam(0, "string", asynParamOctet, &idx1)==asynSuccess);

    {
        Guard G(*portA);
        testOk1(portA->findParam(0, "int32", &idx1)==asynSuccess);

        testOk1(portA->setDoubleParam(0, idx1, 4.2)==asynParamWrongType);
        testOk1(portA->setIntegerParam(0, idx1, 42)==asynSuccess);

        testOk1(portA->getIntegerParam(0, idx1, &ival)==asynSuccess);
        testOk1(ival==42);
    }

    {
        Guard G(*portA);
        std::string stdString;
        char str[20];

        testOk1(portA->findParam(0, "string", &idx1)==asynSuccess);

        testOk1(portA->setStringParam(0, idx1, "Testing 123")==asynSuccess);
        testOk1(portA->getStringParam(0, idx1, sizeof(str)-1, str)==asynSuccess);
        testOk1(strcmp(str, "Testing 123")==0);
        testOk1(portA->getStringParam(0, idx1, stdString)==asynSuccess);
        testOk1(stdString == "Testing 123");
        stdString = "Hello world";
        testOk1(portA->setStringParam(0, idx1, stdString)==asynSuccess);
        stdString = "";
        testOk1(portA->getStringParam(0, idx1, stdString)==asynSuccess);
        testOk1(stdString == "Hello world");
    }

    {
        testOk1(portA->findParam(0, "y", &idx1)==asynSuccess);

        asynInt32Client client(portA->portName, -1, "y");
        testOk1(client.registerInterruptUser(&int32cb)==asynSuccess);

        lastint32 = 1234;
        portA->callParamCallbacks();
        testOk1(cbcount==0);
        testOk1(lastint32==1234);

        epicsInt32 val;
        testOk1(client.read(&val)==asynParamUndefined);

        {
            Guard G(*portA);
            // calls setFlag twice, but should only queue once
            portA->setIntegerParam(0, idx1, 55);
            portA->setIntegerParam(0, idx1, 55);
            testOk1(portA->callParamCallbacks()==asynSuccess);
        }

        testOk1(lastint32==55);
        testOk1(cbcount==1);

        client.write(43);
        testOk1(client.read(&val)==asynSuccess);
        testOk1(val==43);

        testOk1(lastint32==43);
        testOk1(cbcount==2);
    }
}

struct LateClientState {
    int destroyCalls;
    bool destroyed;
    LateClientState() : destroyCalls(0), destroyed(false) {}
};

class LateClientDriver : public asynPortDriver {
    LateClientState& state_;
public:
    LateClientDriver(const char *portName, LateClientState& state)
        : asynPortDriver(portName, 1, asynDrvUserMask | asynInt32Mask,
                         asynInt32Mask, ASYN_DESTRUCTIBLE, 0, 0, 0), state_(state)
    {
        int parameter;
        createParam("value", asynParamInt32, &parameter);
        setIntegerParam(parameter, 42);
    }
    virtual ~LateClientDriver() { state_.destroyed = true; }
    virtual asynStatus drvUserDestroy(asynUser *user)
    {
        ++state_.destroyCalls;
        return asynPortDriver::drvUserDestroy(user);
    }
};

void testLateClientDisconnect(const char *portName, bool managerShutdown)
{
    testDiag("SyncIO and C++ clients outlive %s shutdown",
             managerShutdown ? "asynManager" : "explicit driver");
    LateClientState state;
    LateClientDriver *driver = new LateClientDriver(portName, state);
    asynUser *user = 0;
    epicsInt32 value = 0;
    testOk1(pasynInt32SyncIO->connect(portName, 0, &user, "value") == asynSuccess);
    testOk1(pasynInt32SyncIO->read(user, &value, 1.0) == asynSuccess);
    testOk1(value == 42);
    testOk1(pasynInt32SyncIO->disconnect(user) == asynSuccess);
    testOk1(state.destroyCalls == 1);

    testOk1(pasynInt32SyncIO->connect(portName, 0, &user, "value") == asynSuccess);
    asynInt32Client *client = new asynInt32Client(portName, 0, "value");
    testOk1(client->read(&value) == asynSuccess);
    testOk1(value == 42);
    asynUser *control = pasynManager->createAsynUser(0, 0);
    testOk1(pasynManager->connectDevice(control, portName, 0) == asynSuccess);
    if (managerShutdown) {
        testOk1(pasynManager->shutdownPort(control) == asynSuccess);
    } else {
        driver->shutdownPortDriver();
        delete driver;
        testPass("Explicit shutdown and deletion completed");
    }
    testOk1(state.destroyed);
    // The SyncIO layer cached a non-NULL drvPvt when it connected. The port
    // registration is now defunct and that cached pointer must not be used.
    testOk1(pasynInt32SyncIO->disconnect(user) == asynSuccess);
    delete client;
    testPass("C++ client destruction after driver deletion completed");
    testOk1(state.destroyCalls == 1);
    testOk1(pasynManager->freeAsynUser(control) == asynSuccess);
}

} // namespace

static void checkShutdown(const char *portName) {
    asynUser *pasynUser = pasynManager->createAsynUser(0, 0);
    pasynManager->connectDevice(pasynUser, portName, 0);

    asynStatus status = pasynManager->queueRequest(pasynUser, asynQueuePriorityMedium, 0);
    testOk1(status != asynSuccess);

    int enabled = 1;
    status = pasynManager->isEnabled(pasynUser, &enabled);
    testOk1(status == asynSuccess && enabled == 0);

    status = pasynManager->enable(pasynUser, 1);
    testOk1(status != asynSuccess);

    enabled = 1;
    status = pasynManager->isEnabled(pasynUser, &enabled);
    testOk1(status == asynSuccess && enabled == 0);

    pasynManager->freeAsynUser(pasynUser);
}

MAIN(asynPortDriverTest)
{
    const int testsPerRun = 54;
    const int testRuns = 4;
    const int interfaceTests = 14;
    const int additionalTests = 11;
    const int lateClientTests = 31;
    testPlan(testsPerRun * testRuns + interfaceTests + additionalTests + lateClientTests);
    interruptAccept=1;
    try {
        {
            testDiag("Testing a non-destructible port");
            testA(instantiateDriver("portA", false));
        }
        {
            testDiag("Testing a destructible port, late shutdown");
            testA(instantiateDriver("portB", true));
        }
        {
            testDiag("Testing a destructible port, \"proper\" early shutdown");
            asynPortDriver *tempPort = instantiateDriver("portC", true);
            testA(tempPort);
            std::string portName(tempPort->portName);
            asynUser *pasynUser = pasynManager->createAsynUser(0, 0);
            pasynManager->connectDevice(pasynUser, tempPort->portName, 0);
            pasynManager->shutdownPort(pasynUser);
            pasynManager->freeAsynUser(pasynUser);

            checkShutdown(portName.c_str());
        }
        {
            testDiag("Testing a destructible port, early deletion, shows error message");
            asynPortDriver *tempPort = instantiateDriver("portD", true);
            testA(tempPort);
            std::string portName(tempPort->portName);
            delete tempPort;
            checkShutdown(portName.c_str());
        }
        {
            testDiag("Testing interfaces on a destroyed port");
            char const *portName = "portE";
            asynPortDriver *tempPort = instantiateDriver(portName, true);
            int paramIdx;
            testOk1(tempPort->createParam(0, "int32", asynParamInt32, &paramIdx)==asynSuccess);
            testOk1(tempPort->setIntegerParam(0, paramIdx, 42) == asynSuccess);

            asynUser *pasynUser = pasynManager->createAsynUser(0, 0);
            pasynManager->connectDevice(pasynUser, tempPort->portName, 0);

            asynInterface *pcommonIf = pasynManager->findInterface(pasynUser, "asynCommon", 0);
            asynCommon *pcommon = (asynCommon*)pcommonIf->pinterface;
            asynInterface *pdrvUserIf = pasynManager->findInterface(pasynUser, "asynDrvUser", 0);
            asynDrvUser *pdrvUser = (asynDrvUser*)pdrvUserIf->pinterface;

            epicsInt32 val;
            asynUser *intUser;
            testOk1(pcommon->connect(pcommonIf->drvPvt, pasynUser) == asynSuccess);
            testOk1(pcommon->disconnect(pcommonIf->drvPvt, pasynUser) == asynSuccess);
            testOk1(pdrvUser->create(pdrvUserIf->drvPvt, pasynUser, "int32", 0, 0) == asynSuccess);
            testOk1(pdrvUser->destroy(pdrvUserIf->drvPvt, pasynUser) == asynSuccess);
            testOk1(pasynInt32SyncIO->connect(portName, 0, &intUser, "int32") == asynSuccess);
            testOk1(pasynInt32SyncIO->read(intUser, &val, 1.0) == asynSuccess);

            pasynManager->shutdownPort(pasynUser);

            pcommon->report(pcommonIf->drvPvt, stdout, 0);
            testOk1(pcommon->connect(pcommonIf->drvPvt, pasynUser) == asynDisabled);
            testOk1(pcommon->disconnect(pcommonIf->drvPvt, pasynUser) == asynDisabled);
            testOk1(pdrvUser->create(pdrvUserIf->drvPvt, pasynUser, "int32", 0, 0) == asynDisabled);
            testOk1(pdrvUser->destroy(pdrvUserIf->drvPvt, pasynUser) == asynDisabled);
            // Standard interfaces may return either asynDisabled or asynError
            testOk1(pasynInt32SyncIO->readOnce(portName, 0, &val, 1.0, "int32") != asynSuccess);
            testOk1(pasynInt32SyncIO->read(intUser, &val, 1.0) != asynSuccess);
            testOk1(pasynInt32SyncIO->disconnect(intUser) == asynSuccess);
            pasynManager->freeAsynUser(pasynUser);
        }
        testLateClientDisconnect("lateClientManager", true);
        testLateClientDisconnect("lateClientExplicit", false);
        {
            testDiag("setTraceIOTruncateSize must reject an oversize request, not hang");
            asynUser *pasynUser = pasynManager->createAsynUser(0, 0);
            testOk1(pasynManager->connectDevice(pasynUser, "portA", 0) == asynSuccess);
            /* asynRecord TSIZ of -1, or asynSetTraceIOTruncateSize -1, reaches
             * setTraceIOTruncateSize() as a size_t near SIZE_MAX.  Before the
             * fix callocMustSucceed() looped forever under the global lockTrace
             * mutex, wedging tracing IOC-wide; it must now fail cleanly. */
            testOk1(pasynTrace->setTraceIOTruncateSize(pasynUser, (size_t)-1) == asynError);
            /* A reasonable size still succeeds. */
            testOk1(pasynTrace->setTraceIOTruncateSize(pasynUser, 200) == asynSuccess);
            pasynManager->freeAsynUser(pasynUser);
        }
    } catch(std::exception& e) {
        testAbort("Unhandled C++ exception: %s", e.what());
    }
    return testDone();
}
