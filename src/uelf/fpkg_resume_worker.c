#include "fpkg_resume_worker.h"
#include "utils.h"
#include "shared_area.h"
#include "fpkg-control.h"
#include "fpkg-firmware-profile.h"
#include <errno.h>

extern char sceSblServiceMailbox[];
extern char syscall_after[];

static uint64_t relocated_ppfs_cleanup_kthread_resume(
    const struct fpkg_firmware_profile *profile)
{
    /* 14.22 ppfs_cleanup_kthread_resume is 0x805816a0, immediately after the
     * 1130-byte ppfs_update helper.  The 14.42 helper was probed at +0x450. */
    if(profile->firmware != 0x1442U)
        return 0;
    return (uint64_t)(uintptr_t)sceSblServiceMailbox
         + (UINT64_C(0xffffffff80581af0) - profile->mailbox);
}

/* The UELF runs at CPL3. Arrange for the intercepted getppid syscall to
 * enter the native kernel helper with its existing return address on the
 * kernel stack. The helper then returns through syscall_after normally. */
int try_schedule_fpkg_resume_worker(uint64_t *regs, const uint64_t *args,
                                   uint32_t nr)
{
    if(nr != 7 || args[RDI] != KSTUFF_FPKG_CONTROL_MAGIC ||
       args[RSI] != KSTUFF_FPKG_CONTROL_RESUME_WORKER)
        return 0;

    int error = EINVAL;
    const struct fpkg_firmware_profile *profile = fpkg_firmware_profile_for(FWVER);
    uint64_t context = args[R8], pfs = 0, worker = 0, return_address = 0;
    uint32_t xts = 0, cmac = 0, xts_index = 0, cmac_index = 0;
    uint64_t pairs = __atomic_load_n(
        &shared_area.fpkg_plaintext_key_pairs_outstanding, __ATOMIC_ACQUIRE);
    uint8_t pending = 0, worker_type = 0, worker_suspend = 0;
    if(profile && !context &&
       args[RDX] == KSTUFF_FPKG_PROTOCOL_VERSION &&
       args[RCX] == 0 && args[R9] == KSTUFF_FPKG_CONTROL_READY_TOKEN)
    {
        /* A null context probes only the native syscall return path. */
        error = regs[CS] == 0x20 && (regs[RSP] >> 48) == 0xffff &&
                !copy_u64_from_kernel(&return_address, regs[RSP]) &&
                return_address == (uint64_t)syscall_after ? EAGAIN : EFAULT;
    }
    else if(profile && args[RDX] == KSTUFF_FPKG_PROTOCOL_VERSION &&
       args[RCX] == 0 && args[R9] == KSTUFF_FPKG_CONTROL_READY_TOKEN &&
       (context >> 48) == 0xffff && !(context & 7) &&
       __atomic_load_n(&shared_area.fpkg_a53_patch_ready, __ATOMIC_ACQUIRE) &&
       pairs && pairs <= KSTUFF_FPKG_RESUME_MAX_CONTEXTS &&
       regs[CS] == 0x20 &&
       (regs[RSP] >> 48) == 0xffff &&
       !copy_u64_from_kernel(&return_address, regs[RSP]) &&
       return_address == (uint64_t)syscall_after &&
       !copy_u64_from_kernel(&pfs, context + 0x20) &&
       !copy_u64_from_kernel(&worker, context + profile->worker_offset) &&
       (pfs >> 48) == 0xffff && (worker >> 48) == 0xffff &&
       !(worker & 7) &&
       !copy_u32_from_kernel(&xts, pfs + profile->pfs_xts_offset) &&
       !copy_u32_from_kernel(&cmac, pfs + profile->pfs_cmac_offset) &&
       !copy_u32_from_kernel(&xts_index, context + 0x38) &&
       !copy_u32_from_kernel(&cmac_index, context + 0x3c) &&
       !copy_from_kernel(&pending, context + profile->pending_offset,
                         sizeof(pending)) &&
       !copy_from_kernel(&worker_type, worker + 0xee,
                         sizeof(worker_type)) &&
       !copy_from_kernel(&worker_suspend, worker + 0xe5,
                         sizeof(worker_suspend)) &&
       xts == UINT32_MAX - 2U && cmac == UINT32_MAX - 3U &&
       xts_index != UINT32_MAX && cmac_index != UINT32_MAX &&
       pending == 1 && (worker_type & 0x20) && (worker_suspend & 1))
    {
        error = copy_u64_to_kernel(regs[RDI] + td_retval, 0);
        if(!error)
        {
            /*
             * Synthetic plaintext mounts never register their FD/FC handles
             * with m2storage.  The native ppfs_update... helper passes those
             * handles to mountkey_unregister_pair and does not return on
             * 14.42.  There is no SBL key pair to tear down for this mount, so
             * retire its deferred work directly.  The real ScePprPfsResumeWorker
             * is still parked by suspkt.  Merely clearing its flag leaves it
             * asleep on worker+0xe4 and later unmount hangs in ppfscleanup.
             * Use PPR's native thread-resume cleanup entry instead.  First
             * retire the pending request so the resumed kthread cannot enter
             * the unsupported native key-unregister path.
             */
            const uint8_t no_pending = 0;
            error = copy_to_kernel(context + profile->pending_offset,
                                   &no_pending, sizeof(no_pending));
            uint64_t resume_target = relocated_ppfs_cleanup_kthread_resume(profile);
            if(!error && resume_target)
            {
                regs[RDI] = context;
                regs[RIP] = resume_target;
                return 1;
            }
            if(!error)
                error = ENOSYS;
        }
    }
    regs[RAX] = error;
    regs[RSP] += sizeof(uint64_t);
    regs[RIP] = (uint64_t)syscall_after;
    return 1;
}
