#pragma once

#include <array>
#include <cstddef>

#include <oaknut/oaknut.hpp>

#include "nxemu-module-spec/cpu.h"

// Emits the read of the guest clock in place of an MRS of the counter. Keeps every other register and
// the flags. load_clock puts the address of the NativeGuestClock into the register it gets.
template <typename Code, typename LoadClock>
void EmitGuestClockRead(Code & c, oaknut::XReg dest, LoadClock && load_clock)
{
    using namespace oaknut::util;

    std::array<int, 6> scratch;
    for (int i = 0, reg = 0; i < 6; ++reg)
    {
        if (reg != dest.index())
        {
            scratch[i++] = reg;
        }
    }
    const oaknut::XReg clock{scratch[0]}, sequence{scratch[1]}, host_anchor{scratch[2]}, guest_anchor{scratch[3]}, factor{scratch[4]}, check{scratch[5]};

    c.STP(clock, sequence, SP, PRE_INDEXED, -48);
    c.STP(host_anchor, guest_anchor, SP, 16);
    c.STP(factor, check, SP, 32);
    load_clock(clock);

    oaknut::Label retry;
    c.l(retry);
    c.LDAR(sequence.toW(), clock);
    c.TBNZ(sequence.toW(), 0, retry);
    c.LDR(host_anchor, clock, offsetof(NativeGuestClock, host_anchor));
    c.LDR(guest_anchor, clock, offsetof(NativeGuestClock, guest_anchor));
    c.MRS(dest, oaknut::SystemReg::CNTVCT_EL0);

    // The processor may read the counter early, before the anchor of a new speed: that is its start.
    c.SUB(dest, dest, host_anchor);
    c.BIC(dest, dest, dest, oaknut::LogShift::ASR, 63);

    c.LDR(host_anchor, clock, offsetof(NativeGuestClock, factor_low));
    c.LDR(factor, clock, offsetof(NativeGuestClock, factor_high));

    // The address of this load depends on the counter, so it can only come after it.
    c.DMB(oaknut::BarrierOp::ISHLD);
    c.EOR(check, dest, dest);
    c.LDR(check.toW(), clock, check);
    c.EOR(check.toW(), check.toW(), sequence.toW());
    c.CBNZ(check.toW(), retry);

    c.UMULH(host_anchor, dest, host_anchor);
    c.MADD(dest, dest, factor, host_anchor);
    c.ADD(dest, dest, guest_anchor);

    c.LDP(factor, check, SP, 32);
    c.LDP(host_anchor, guest_anchor, SP, 16);
    c.LDP(clock, sequence, SP, POST_INDEXED, 48);
}
