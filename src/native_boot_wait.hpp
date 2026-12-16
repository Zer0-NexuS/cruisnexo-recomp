#pragma once
#include "c32.hpp"
#include "local_rom_code_guard.hpp"

// Execute the known startup audio-ready polling loop in bounded batches.
// The DSP still runs to each original status sample. No timeout is removed.
inline std::uint64_t collapse_startup_audio_wait(tms320c3x_device& cpu, std::uint64_t deadline) {
    auto& bus = cpu.bus;
    if (cpu.m_pc != 0xc663 || !cpu.aot || !bus.dcs_worker || bus.trace_enabled ||
        bus.device_trace || cpu.before_instruction || cpu.record_visited) return 0;
    const auto st = cpu.m_r[TMR_ST].integer();
    const auto ie = cpu.m_r[TMR_IE].integer();
    if (cpu.m_delayed || cpu.m_irq_pending || cpu.m_is_idling || cpu.m_is_lopower || (st & RMFLAG)) return 0;
    if ((st & GIEFLAG) && ((ie & ~15u) || (cpu.m_r[TMR_IF].integer() & ie) || (cpu.m_irq_state & ie))) return 0;
    if (bus.ioasic.irq || ((bus.ioasic.reg[15] & 1u) && (bus.ioasic.reg[15] & 0xc0u))) return 0;
    if (cpu.m_r[TMR_AR0].integer() != 0x99000a) return 0;
    const auto remaining = cpu.m_r[TMR_R5].integer();
    if (remaining < 17 || remaining > INT32_MAX) return 0;
    if (!local_rom_code_matches<5>(bus.ram, 0xc663,
        "31514fa975c0a4420e09d60f895980def7e56ac1f6bf5eab0ea2fb0f6a8aa31e")) return 0;

    const auto& z = bus.zeus;
    deadline = std::min({deadline,z.next_blank(),z.fifo_timer.deadline,z.irq0_clear,bus.fw.reset_deadline});
    if (deadline <= cpu.cycles) return 0;
    const auto count = std::min({(deadline - cpu.cycles - 1) / 8, std::uint64_t(remaining - 1),
                                 std::uint64_t(512)});
    if (count < 16) return 0;

    const auto sampled = bus.dcs_worker->poll_boot_status(cpu.cycles + 2, unsigned(count));
    const auto repeated = sampled.samples - unsigned(sampled.ready);
    const auto consumed = repeated * 8 + (sampled.ready ? 4 : 0);
    const int final_phase = sampled.ready ? 1 : 4;
    bus.ioasic.inputs[3] = 0xfff8 | (bus.cabinet.keypad_read() & 7);
    bus.ioasic.pic.advance(cpu.cycles + (sampled.samples - 1) * 8 + 3);
    cpu.m_r[TMR_R5].i32[0] = remaining - sampled.samples + 1;
    cpu.subi_imm(bus.ram[0xc663]);
    cpu.m_r[TMR_R0].i32[0] = sampled.status;
    cpu.tstb_imm(bus.ram[0xc666]);
    cpu.instructions += repeated * 5 + (sampled.ready ? 4 : 0);
    bus.reads += repeated * 6 + (sampled.ready ? 5 : 0);
    cpu.m_pc = sampled.ready ? 0xc667 : 0xc663;
    cpu.burn_cycle(consumed - final_phase);
    bus.advance();
    cpu.burn_cycle(final_phase);
    return sampled.samples;
}
