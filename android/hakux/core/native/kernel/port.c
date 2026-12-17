/*
 * hakuX native core — port-buffer exports and the SMC scratch register.
 *
 * READ_PORT_BUFFER_* / WRITE_PORT_BUFFER_* are the string forms of IN/OUT:
 * Port is the port address (a small integer in a pointer), Buffer a guest
 * buffer and Count the number of 1-, 2- or 4-byte elements. The devices
 * behind the ports are the native ones (native/dev/ports.c).
 */
#include "native/kernel/kernel.h"
#include "native/dev/dev.h"

static uint64_t read_port_buffer(NcKernel *k, const uint32_t *a, unsigned width)
{
    const uint16_t port = (uint16_t)a[0];
    uint8_t *buf = nc_vm_host(k->vm, a[1]);
    for (uint32_t i = 0; i < a[2]; i++) {
        const uint32_t v = nc_port_in(port, width);
        if (width == 1) {
            buf[i] = (uint8_t)v;
        } else if (width == 2) {
            nc_wr16(buf + i * 2, (uint16_t)v);
        } else {
            nc_wr32(buf + i * 4, v);
        }
    }
    return 0;
}

static uint64_t write_port_buffer(NcKernel *k, const uint32_t *a, unsigned width)
{
    const uint16_t port = (uint16_t)a[0];
    const uint8_t *buf = nc_vm_host(k->vm, a[1]);
    for (uint32_t i = 0; i < a[2]; i++) {
        const uint32_t v = width == 1 ? buf[i] : width == 2 ? nc_rd16(buf + i * 2) : nc_rd32(buf + i * 4);
        nc_port_out(port, width, v);
    }
    return 0;
}

static uint64_t ReadPortBufferUchar(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return read_port_buffer(k, a, 1);
}

static uint64_t ReadPortBufferUshort(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return read_port_buffer(k, a, 2);
}

static uint64_t ReadPortBufferUlong(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return read_port_buffer(k, a, 4);
}

static uint64_t WritePortBufferUchar(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return write_port_buffer(k, a, 1);
}

static uint64_t WritePortBufferUshort(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return write_port_buffer(k, a, 2);
}

static uint64_t WritePortBufferUlong(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    return write_port_buffer(k, a, 4);
}

/* HalWriteSMCScratchRegister(ScratchRegister): the SMC's scratch byte has no
 * effect on this host (there is no SMC); the write succeeds as the SMBus
 * settings do in STUBS.md. */
static uint64_t HalWriteSMCScratchRegister(NcKernel *k, NcFrame *f, const uint32_t *a)
{
    static bool logged;
    if (!logged) {
        logged = true;
        nc_log("hakuX-native", "hal: SMC scratch register %02x ignored", a[0] & 0xFF);
    }
    return NC_STATUS_SUCCESS;
}

void nc_port_register(NcKernel *k)
{
    nc_kernel_impl(k, "READ_PORT_BUFFER_UCHAR", ReadPortBufferUchar);
    nc_kernel_impl(k, "READ_PORT_BUFFER_USHORT", ReadPortBufferUshort);
    nc_kernel_impl(k, "READ_PORT_BUFFER_ULONG", ReadPortBufferUlong);
    nc_kernel_impl(k, "WRITE_PORT_BUFFER_UCHAR", WritePortBufferUchar);
    nc_kernel_impl(k, "WRITE_PORT_BUFFER_USHORT", WritePortBufferUshort);
    nc_kernel_impl(k, "WRITE_PORT_BUFFER_ULONG", WritePortBufferUlong);
    nc_kernel_impl(k, "HalWriteSMCScratchRegister", HalWriteSMCScratchRegister);
}