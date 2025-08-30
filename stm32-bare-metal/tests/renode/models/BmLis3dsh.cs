// SPDX-License-Identifier: Apache-2.0
//
// LIS3DSH accelerometer model for Renode (spec section 7.3, RN-SPI-01,
// RN-ACC-01). Written from the LIS3DSH datasheet register map:
//   0x0F WHO_AM_I = 0x3F
//   0x20 CTRL_REG4: ODR[7:4], BDU, ZEN, YEN, XEN
//   0x23 CTRL_REG3: DR_EN[7], IEA[6], INT1_EN[3]
//   0x24 CTRL_REG5, 0x25 CTRL_REG6 (ADD_INC[4])
//   0x28..0x2D OUT_X_L .. OUT_Z_H (two's complement, 16-bit)
// SPI framing: first byte is the address with bit 7 set for a read; with
// ADD_INC the address increments on each further byte. Chip select is the
// GPIO input 0 (wired from PE3): a rising edge ends the transaction.
// When DR_EN and an output data rate are set, the model produces a new
// sample at the ODR and raises Int1 (wired to PE0) until the outputs are
// read, like the part's data-ready signal.
using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.SPI;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Sensors
{
    public class BmLis3dsh : ISPIPeripheral, IGPIOReceiver
    {
        public BmLis3dsh(IMachine machine)
        {
            this.machine = machine;
            Int1 = new GPIO();
            Int2 = new GPIO();
            Reset();
        }

        public GPIO Int1 { get; }
        public GPIO Int2 { get; }

        // Raw counts; +/-2 g full scale is 0.06 mg per digit, so 16667 is 1 g.
        public short X { get; set; }
        public short Y { get; set; }
        public short Z { get; set; } = 16667;
        public ulong SamplesProduced => samples;

        public void Reset()
        {
            Array.Clear(regs, 0, regs.Length);
            regs[0x0F] = 0x3F;
            regs[0x20] = 0x07;
            state = State.Idle;
            Int1.Unset();
            Int2.Unset();
            StopTimer();
        }

        public byte Transmit(byte data)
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
                if((regs[0x25] & 0x10) != 0 || reading)
                {
                    address = (byte)((address + 1) & 0x7F);
                }
                return ret;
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

        private byte ReadReg(byte reg)
        {
            if(reg >= 0x28 && reg <= 0x2D)
            {
                var v = new short[] { X, Y, Z }[(reg - 0x28) / 2];
                if(reg == 0x2D)
                {
                    Int1.Unset(); // reading the last output clears data ready
                }
                return (byte)(((reg - 0x28) % 2 == 0) ? (v & 0xFF) : ((v >> 8) & 0xFF));
            }
            return regs[reg];
        }

        private void WriteReg(byte reg, byte value)
        {
            if(reg == 0x0F)
            {
                return; // read only
            }
            regs[reg] = value;
            if(reg == 0x20 || reg == 0x23)
            {
                UpdateTimer();
            }
        }

        private void UpdateTimer()
        {
            var odr = (regs[0x20] >> 4) & 0xF;
            var hz = odr == 0 ? 0 : OdrTable[Math.Min(odr, OdrTable.Length - 1)];
            var drdy = (regs[0x23] & 0x80) != 0;
            StopTimer();
            if(hz > 0 && drdy)
            {
                period = TimeInterval.FromMicroseconds((ulong)(1000000 / hz));
                Schedule();
            }
        }

        private void Schedule()
        {
            running = true;
            machine.ScheduleAction(period, _ => Tick());
        }

        private void Tick()
        {
            if(!running)
            {
                return;
            }
            samples++;
            Int1.Set(); // new data ready
            Schedule();
        }

        private void StopTimer()
        {
            running = false;
        }

        private static readonly int[] OdrTable = { 0, 3, 6, 12, 25, 50, 100, 400, 800, 1600 };
        private readonly IMachine machine;
        private readonly byte[] regs = new byte[0x80];
        private State state;
        private byte address;
        private bool reading;
        private bool running;
        private ulong samples;
        private TimeInterval period;

        private enum State
        {
            Idle,
            Data
        }
    }
}
