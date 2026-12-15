/*
 * PortPilot QNX demo: a minimal resource manager.
 *
 * Exposes /dev/portpilot on QNX:
 *   read   -> text line "counter=<n> uptime=<s>\n"
 *   write  -> any write increments the counter
 *   devctl PP_DCMD_GET_COUNTER -> uint32 counter
 *   devctl PP_DCMD_RESET       -> counter = 0
 *
 * Resource managers are the QNX-native replacement for the Linux pattern of
 * poking /proc and /sys files: the driver owns the state, clients use
 * ordinary POSIX file I/O plus devctl() for device-specific operations.
 *
 * The handlers follow the standard iofunc pattern: verify access with the
 * iofunc_*_verify helpers, set byte counts with the _IO_SET_*_NBYTES
 * macros, and answer devctl with _RESMGR_PTR over the output header. The
 * dispatch loop is single-threaded, so the read snapshot buffer below is
 * not shared across concurrent handlers.
 *
 * On a non-QNX host it prints build guidance and exits.
 */

#include <stdio.h>

#ifdef __QNX__

typedef struct _iofunc_attr iofunc_attr_t;
typedef struct _iofunc_ocb iofunc_ocb_t;
#define RESMGR_HANDLE_T iofunc_attr_t
#define RESMGR_OCB_T iofunc_ocb_t
#include <sys/iofunc.h>
#include <devctl.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dcmd_all.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <time.h>
#include <unistd.h>

/* Custom devctl commands. Direction is encoded with __DIOF (data returned
 * to the caller) and __DION (no data); _DCMD_MISC is the base for
 * miscellaneous device commands. */
#define PP_DCMD_GET_COUNTER __DIOF(_DCMD_MISC, 1, uint32_t)
#define PP_DCMD_RESET __DION(_DCMD_MISC, 2)

static uint32_t counter;
static struct timespec started;

static uint32_t uptime_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long seconds = now.tv_sec - started.tv_sec;
    if (now.tv_nsec < started.tv_nsec)
        seconds--;
    return seconds < 0 ? 0 : (uint32_t)seconds;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    static char snapshot[64];
    static int snapshot_length;

    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    if (ocb->offset == 0) {
        snapshot_length = snprintf(snapshot, sizeof(snapshot),
                                   "counter=%u uptime=%u\n",
                                   counter, uptime_seconds());
        if (snapshot_length < 0)
            return EIO;
    }
    if (ocb->offset >= snapshot_length) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    int available = snapshot_length - (int)ocb->offset;
    int nbytes = (int)msg->i.nbytes < available ? (int)msg->i.nbytes : available;
    SETIOV(ctp->iov, snapshot + ocb->offset, nbytes);
    _IO_SET_READ_NBYTES(ctp, nbytes);
    ocb->offset += nbytes;
    return _RESMGR_NPARTS(1);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    counter++;
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return _RESMGR_NPARTS(0);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;
    switch (msg->i.dcmd) {
    case PP_DCMD_GET_COUNTER: {
        uint32_t *data = (uint32_t *)_DEVCTL_DATA(msg->o);
        *data = counter;
        msg->o.nbytes = sizeof(*data);
        msg->o.ret_val = EOK;
        return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + sizeof(*data));
    }
    case PP_DCMD_RESET:
        counter = 0;
        msg->o.nbytes = 0;
        msg->o.ret_val = EOK;
        return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o));
    default:
        return ENOSYS;
    }
}

int main(void)
{
    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return 1;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    iofunc_attr_t attr;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    attr.nbytes = 0;

    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.write = io_write;
    io_funcs.devctl = io_devctl;

    int id = resmgr_attach(dpp, &rattr, "/dev/portpilot", _FTYPE_ANY, 0,
                           &connect_funcs, &io_funcs, &attr);
    if (id < 0) {
        perror("resmgr_attach");
        return 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &started);
    printf("/dev/portpilot ready\n");
    fflush(stdout);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("dispatch_context_alloc");
        return 1;
    }
    for (;;) {
        if (!dispatch_block(ctp)) {
            perror("dispatch_block");
            return 1;
        }
        dispatch_handler(ctp);
    }
}

#else

int main(void)
{
    puts("resmgr_portpilot is a QNX target program (resource manager).");
    puts("Build it with: source ~/qnx800/qnxsdp-env.sh && make qnx ARCH=x86_64");
    puts("On the target: ./resmgr_portpilot & cat /dev/portpilot");
    return 0;
}

#endif
