# Port worker shutdown tests

Run the host suite from the asyn top directory after building:

```sh
make runtests
```

`asynPortThreadTest` covers priority ordering, reversible disable/re-enable,
explicit shutdown/deletion, manager shutdown, fallback destruction, repeated
lifecycles and shutdown calls, pending cancellation and timeout, active normal
and connect callbacks, self-shutdown/self-free, device-only shutdown, and late
SyncIO/C++ disconnect after worker retirement. Watchdog monitor callbacks and
events synchronize the assertions; no sleep is used to infer worker retirement.
The late clients omit drvInfo so this coverage is independent of the separate
drvInfo late-client disconnect fix. That fix can be combined with this branch
on a local integration branch for application testing.

`asynPortThreadExitTest` holds the first worker before its entry function to
exercise watchdog initialization versus exit-hook ordering. It then exits with
an active callback and six ports that have not processed a request, checks
thread-exit notifications, and repeats exit cleanup and late manager cleanup.
Coverage includes a multi-device driver and a manager-only multi-device port
whose device zero was already shut down. Exit cleanup must preserve the driver's
device-zero destruction notification, then make the whole port defunct before
waiting for its shared worker. Another device still runs before process exit,
and late requests are rejected after whole-port cleanup. Its startup hook and
state live for the standalone test process.

These programs call `epicsExitCallAtExits()` and must run in separate host test
processes, rather than the IOC batch harness. The monitor test needs Base
3.14.10 or later; the startup-hook test needs Base 3.15 or later. The Makefile
omits them for older versions. Both also support an `EPICS_LIBCOM_ONLY` build.

For Memcheck, run each new executable from `asyn/asynPortDriver/unittest/O.<arch>`:

```sh
timeout 90s valgrind --vgdb=no --tool=memcheck \
    --leak-check=full --show-leak-kinds=all \
    --errors-for-leak-kinds=definite,indirect --default-suppressions=no \
    --num-callers=28 --error-exitcode=99 \
    --xml=yes --xml-file=asynPortThreadTest.xml ./asynPortThreadTest
```

Repeat for `asynPortThreadExitTest`. `timeout` is a Unix runner convenience;
use the platform's test timeout mechanism elsewhere. No suppressions are
needed for the new tests on the tested Linux/Base 7 combination. Check that
the XML ends with `FINISHED`, contains no non-leak errors, and has no definitely
or indirectly lost blocks. Still-reachable manager registries and possible
losses from process-lifetime Base timer threads remain visible.

Runtime shutdown stays asynchronous. A port worker retires after its active
callback and manager epilogue return. Pending requests remain cancellable and
timers continue to run; the worker stops selecting requests when the whole port
is defunct. Driver code must still quiesce its own resource users before deleting
driver resources. This change does not make concurrent driver deletion safe.

Process exit cleanup should run on a control thread after clients quiesce.
Use `epicsExitLater()` when initiating process exit from a port callback.
Calling `epicsExitCallAtExits()` and continuing work is not a supported way to
restart Base's watchdog. Exit cleanup can wait indefinitely for an active
callback that never returns. Device-only shutdown leaves the shared port
worker running. Defunct port names and manager records remain reserved.
