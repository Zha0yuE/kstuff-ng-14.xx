# PS5 14.42 FPKG Rest Mode fix (`mounts=1`)

This fork is based on Pyro1992's `kstuff-ng-14.xx` branch
`test/rest-mode-appswap-wait` at commit `7f81c067433ee2bafaf9c2c2422fd9e8f7d96f4f`
(`rest-mode-test-2`). The changes in this fork target **retail PS5 firmware 14.42**
with kstuff's synthetic-plaintext FPKG mounts.

## What was failing

Pyro's APPSWAP/A53MM wait and the post-wake alias-1423 reinstall both completed,
but restoring the retained FPKG mount still failed later in the resume path:

1. The UELF `RESUME_WORKER` handler redirected execution into the native
   `ppfs_update_cmac_and_sbl_handle` helper. That helper expects real XTS/CMAC
   handles registered with SBE. Synthetic-plaintext mounts instead use the
   sentinel handles `0xfffffffd` and `0xfffffffc`, which are never registered
   in m2storage. On 14.42 this native path did not return.
2. A first workaround cleared the deferred-work flag and suspend bit and let
   the system resume the display. That was only a partial fix: the real
   `ScePprPfsResumeWorker` kernel thread was still parked in the suspkt wait
   queue. Stopping or switching the game then blocked
   `SceLncTerminateMountRoot` in `ppfscleanup`, and a second Rest Mode cycle
   could not complete.

## Fix

The working change is in `src/uelf/fpkg_resume_worker.c`:

- For synthetic-plaintext mounts, retire the deferred request by clearing the
  context's pending byte. This avoids replaying the unsupported native
  SBE-key unregister path.
- Invoke the 14.42 `ppfs_cleanup_kthread_resume(context)` path through the
  existing intercepted-syscall stack/return mechanism. This lets the native
  PPR cleanup actually resume and wake the parked `ScePprPfsResumeWorker`
  kthread instead of only modifying its suspend flag.

The branch also contains the synchronous breadcrumb instrumentation used to
find and validate the fix:

- `src/fpkg/exp_trace.c` appends and `fsync`s stage records to
  `/data/kstuff_exp.log`.
- `a53_transport.c`, `fpkg_msgbuf_backend.c`, `fpkg_manager.c`, and
  `fpkg_alias_worker.S` record host and A53 worker progress without relying on
  the asynchronous kernel log writer.

This is therefore a **diagnostic validation build**, not a minimal-overhead
release build. The diagnostics are useful if reporting a new failure and can
be reduced in a later release after preserving the UELF fix above.

## Hardware validation

Tested on one retail PS5 running firmware 14.42 with a synthetic-plaintext
FPKG game left running across Rest Mode.

| Stage | Observed result |
| --- | --- |
| Boot install | `DIAG INSTALL result=0`, marker `0xc0de0001`, status 0, `74/74` verified, `validation end rc=0` |
| First suspend | `shadow contexts armed mounts=1`, `request=0x20 confirmed` |
| First wake | APPSWAP/A53MM settled after 1500 ms; reinstall 20039 ms; native resume helper returned `0x0`; `pending=0 suspended=0`; `request=0x1 confirmed` |
| Stop / switch game | P2 synthetic-key cleanup completed; no `ppfscleanup` stall |
| Second suspend/wake | Settled after 2600 ms; reinstall 19850 ms; native resume helper returned `0x0`; `pending=0 suspended=0`; `request=0x1 confirmed` |
| Second cleanup | `cleanup planted=2 emulated=2 last_fail=0x0`; system remained online and responsive |

The tester also confirmed that stopping or switching games and the second
Rest Mode cycle behaved normally.

Verified ELF SHA-256:

```text
d4ab5b04b04aa91f76ba057739a110cbec8508de79d66c89c38b18ab73e27670
```

## Scope and caveats

- This branch is intended for **14.42 only**. The native resume target is
  firmware-specific; the changed UELF path rejects other firmware versions.
- The validation covers one console, two consecutive `mounts=1` Rest Mode
  cycles, and stopping/switching FPKG games. Other game titles, many repeated
  cycles, other console models, and other firmware versions are not claimed.
- Rest Mode and kernel-patching experiments can lose unsaved progress or leave
  the console needing a hard reboot. Back up saves and keep a recovery method.
- Credit for the underlying kstuff-ng work, the 14.42 port, the APPSWAP/A53MM
  wait, and the original Rest Mode test build belongs to the upstream authors
  and contributors listed in [README.md](README.md).
