// SPDX-License-Identifier: Apache-2.0
//
// LIS3DSH accelerometer model for Renode (spec section 7.3, RN-SPI-01,
// RN-ACC-01 to RN-ACC-03). Written from the LIS3DSH datasheet register map:
//   0x0F WHO_AM_I = 0x3F
//   0x20 CTRL_REG4: ODR[7:4], BDU, ZEN, YEN, XEN
//   0x23 CTRL_REG3: DR_EN[7], IEA[6], INT1_EN[3]
//   0x24 CTRL_REG5
//   0x25 CTRL_REG6: FIFO_EN[6], WTM_EN[5], ADD_INC[4], P1_EMPTY[3], P1_WTM[2],
//        P1_OVERRUN[1]
//   0x28..0x2D OUT_X_L .. OUT_Z_H (two's complement, 16-bit)
//   0x2E FIFO_CTRL: FMODE[7:5] (000 bypass, 001 FIFO, 010 stream), WTMP[4:0]
//   0x2F FIFO_SRC: WTM[7], OVRN_FIFO[6], EMPTY[5], FSS[4:0]
// The CTRL_REG6 bits other than FIFO_EN and ADD_INC, the FMODE codes and the
// FIFO_SRC layout are not stated elsewhere in the repository: check them
// against the datasheet, like the firmware (services/sensors/bm_acc.h).
//
// SPI framing: first byte is the address with bit 7 set for a read; with
// ADD_INC the address increments on each further byte. Chip select is the
// GPIO input 0 (wired from PE3): a rising edge ends the transaction.
//
// Output data rate: CTRL_REG4 ODR (0001 3.125 Hz to 0110 100 Hz, 0111 400 Hz,
// 1000 800 Hz, 1001 1600 Hz) sets a LimitTimer on the machine's virtual clock,
// so samples are produced at the ODR in virtual time. The timer runs while
// DR_EN is set or the FIFO is active.
//
// Data-ready mode (FIFO inactive): each sample raises Int1 (wired to PE0)
// until OUT_Z_H is read, like the part's data-ready signal. Clearing DR_EN
// drops Int1.
//
// FIFO mode (FIFO_EN set and FMODE not bypass): each sample (X, Y, Z at that
// moment) goes into a 32-entry FIFO. In stream mode a full FIFO drops its
// oldest entry and sets OVRN_FIFO; in FIFO mode (001) a full FIFO stops
// collecting and sets OVRN_FIFO. A read of OUT_X_L to OUT_Z_H returns the
// oldest entry, and after OUT_Z_H the address wraps to OUT_X_L and the entry
// is popped, so a burst of n x 6 bytes reads n samples. OVRN_FIFO clears on
// the first pop. Int1 follows (INT1_EN and (P1_WTM and level >= WTMP, or
// P1_OVERRUN and OVRN_FIFO, or P1_EMPTY and empty)); DR_EN is ignored while
// the FIFO is active. Leaving FIFO mode (FIFO_EN clear or bypass) empties the
// FIFO and drops Int1. FSS reports min(level, 31); how the part encodes a
// full FIFO there was not checked. Whether WTM_EN limits the FIFO depth to
// the watermark (see bm_acc.c) is not modelled: the depth is always 32.
using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.SPI;
using Antmicro.Renode.Peripherals.Timers;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Sensors
{
    public class BmLis3dsh : ISPIPeripheral, IGPIOReceiver
    {
        public BmLis3dsh(IMachine machine)
        {
            Int1 = new GPIO();
            Int2 = new GPIO();
            odrTimer = new LimitTimer(machine.ClockSource, 1000000, this, "odr", limit: 10000,
                                      direction: Direction.Descending, enabled: false,
                                      workMode: WorkMode.Periodic, eventEnabled: true, autoUpdate: true);
            odrTimer.LimitReached += Tick;
            Reset();
        }

        public GPIO Int1 { get; }
        public GPIO Int2 { get; }

        // Raw counts; +/-2 g full scale is 0.06 mg per digit, so 16667 is 1 g.
        public short X { get; set; }
        public short Y { get; set; }
        public short Z { get; set; } = 16667;
        public ulong SamplesProduced => samples;
        public int FifoLevel
        {
            get
            {
                lock(sync)
                {
                    return fifo.Count;
                }
            }
        }
        public ulong FifoOverruns => overruns;

        public void Reset()
        {
            lock(sync)
            {
                Array.Clear(regs, 0, regs.Length);
                regs[0x0F] = 0x3F;
                regs[0x20] = 0x07;
                state = State.Idle;
                fifo.Clear();
                overrun = false;
                fifoWasActive = false;
                Int1.Unset();
                Int2.Unset();
                odrTimer.Enabled = false;
            }
        }

        public byte Transmit(byte data)
        {
            lock(sync)
            {
                switch(state)
                {
                case State.Idle:
                    address = (byte)(data & 0x7F);
                    reading = (data & 0x80) != 0;
                    state = State.Data;
                    return 0;
                default:
                    byte ret = 0;
                    if(reading)
                    {
                        ret = ReadReg(address);
                    }
                    else
                    {
                        WriteReg(address, data);
                    }
                    if(reading && address == 0x2D && FifoActive)
                    {
                        // FIFO read: wrap to OUT_X_L and pop the entry just read.
                        address = 0x28;
                        Pop();
                    }
                    else if((regs[0x25] & 0x10) != 0 || reading)
                    {
                        address = (byte)((address + 1) & 0x7F);
                    }
                    return ret;
                }
            }
        }

        public void FinishTransmission()
        {
            state = State.Idle;
        }

        public void OnGPIO(int number, bool value)
        {
            // Chip select (active low) on input 0: deselect ends the frame.
            if(number == 0 && value)
            {
                state = State.Idle;
            }
        }

        private bool FifoActive => (regs[0x25] & 0x40) != 0 && ((regs[0x2E] >> 5) & 0x7) != 0;

        private bool StreamMode => ((regs[0x2E] >> 5) & 0x7) != 0x1;

        private byte ReadReg(byte reg)
        {
            if(reg >= 0x28 && reg <= 0x2D)
            {
                short[] v;
                if(FifoActive)
                {
                    v = fifo.Count > 0 ? fifo.Peek() : new short[] { X, Y, Z };
                }
                else
                {
                    v = new short[] { X, Y, Z };
                    if(reg == 0x2D)
                    {
                        Int1.Unset(); // reading the last output clears data ready
                    }
                }
                var s = v[(reg - 0x28) / 2];
                return (byte)(((reg - 0x28) % 2 == 0) ? (s & 0xFF) : ((s >> 8) & 0xFF));
            }
            if(reg == 0x2F)
            {
                return FifoSrc();
            }
            return regs[reg];
        }

        private byte FifoSrc()
        {
            var level = fifo.Count;
            var v = Math.Min(level, 31) & 0x1F;
            if(level >= (regs[0x2E] & 0x1F))
            {
                v |= 0x80;
            }
            if(overrun)
            {
                v |= 0x40;
            }
            if(level == 0)
            {
                v |= 0x20;
            }
            return (byte)v;
        }

        private void WriteReg(byte reg, byte value)
        {
            if(reg == 0x0F || reg == 0x2F)
            {
                return; // read only
            }
            regs[reg] = value;
            if(reg == 0x23 && (value & 0x80) == 0 && !FifoActive)
            {
                Int1.Unset(); // data ready no longer routed to INT1
            }
            if(reg == 0x23 || reg == 0x25 || reg == 0x2E)
            {
                UpdateFifo();
            }
            if(reg == 0x20 || reg == 0x23 || reg == 0x25 || reg == 0x2E)
            {
                UpdateTimer();
            }
        }

        private void UpdateFifo()
        {
            var active = FifoActive;
            if(!active)
            {
                fifo.Clear();
                overrun = false;
                if(fifoWasActive)
                {
                    Int1.Unset();
                }
            }
            fifoWasActive = active;
            if(active)
            {
                UpdateFifoInt1();
            }
        }

        private void UpdateFifoInt1()
        {
            var level = fifo.Count;
            var wtm = (regs[0x25] & 0x04) != 0 && level >= (regs[0x2E] & 0x1F);
            var ovr = (regs[0x25] & 0x02) != 0 && overrun;
            var empty = (regs[0x25] & 0x08) != 0 && level == 0;
            var enabled = (regs[0x23] & 0x08) != 0;
            Int1.Set(enabled && (wtm || ovr || empty));
        }

        private void Pop()
        {
            if(fifo.Count > 0)
            {
                fifo.Dequeue();
                overrun = false;
            }
            UpdateFifoInt1();
        }

        private void UpdateTimer()
        {
            var odr = (regs[0x20] >> 4) & 0xF;
            var us = OdrPeriodUs[Math.Min(odr, OdrPeriodUs.Length - 1)];
            var drdy = (regs[0x23] & 0x80) != 0;
            var run = us > 0 && (drdy || FifoActive);
            if(!run)
            {
                odrTimer.Enabled = false;
                return;
            }
            if(!odrTimer.Enabled || odrTimer.Limit != us)
            {
                odrTimer.Enabled = false;
                odrTimer.Limit = us;
                odrTimer.Value = us;
                odrTimer.Enabled = true;
            }
        }

        private void Tick()
        {
            lock(sync)
            {
                samples++;
                if(FifoActive)
                {
                    if(fifo.Count >= FifoDepth)
                    {
                        overrun = true;
                        overruns++;
                        if(StreamMode)
                        {
                            fifo.Dequeue();
                            fifo.Enqueue(new short[] { X, Y, Z });
                        }
                    }
                    else
                    {
                        fifo.Enqueue(new short[] { X, Y, Z });
                    }
                    UpdateFifoInt1();
                }
                else if((regs[0x23] & 0x80) != 0)
                {
                    Int1.Set(); // new data ready
                }
            }
        }

        private const int FifoDepth = 32;
        // ODR code to period in microseconds (0 is power down).
        private static readonly ulong[] OdrPeriodUs = { 0, 320000, 160000, 80000, 40000, 20000, 10000, 2500, 1250, 625 };
        private readonly LimitTimer odrTimer;
        private readonly object sync = new object();
        private readonly byte[] regs = new byte[0x80];
        private readonly Queue<short[]> fifo = new Queue<short[]>();
        private State state;
        private byte address;
        private bool reading;
        private bool overrun;
        private bool fifoWasActive;
        private ulong samples;
        private ulong overruns;

        private enum State
        {
            Idle,
            Data
        }
    }
}
