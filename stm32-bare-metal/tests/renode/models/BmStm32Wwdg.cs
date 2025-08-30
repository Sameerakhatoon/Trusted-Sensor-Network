// SPDX-License-Identifier: Apache-2.0
//
// STM32F4 window watchdog model for Renode (spec section 7.3; Renode's
// platform has no WWDG). From the RM0090 WWDG chapter:
//   CR  0x00: T[6:0] counter, WDGA[7] activation (set only, cleared by reset)
//   CFR 0x04: W[6:0] window, WDGTB[8:7] timer base, EWI[9]
//   SR  0x08: EWIF[0], rc_w0
// The counter decrements every 4096 x 2^WDGTB PCLK1 cycles (Pclk1Hz). When
// it goes from 0x40 to 0x3F the device resets; at 0x40 the early wake-up
// interrupt fires if EWI is set. Writing CR while the counter is above the
// window value also resets (a refresh outside the window).
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    public class BmStm32Wwdg : IDoubleWordPeripheral, IKnownSize
    {
        public BmStm32Wwdg(IMachine machine)
        {
            this.machine = machine;
            IRQ = new GPIO();
            Reset();
        }

        public long Size => 0x400;
        public GPIO IRQ { get; }
        public uint Pclk1Hz { get; set; } = 42000000;
        public ulong Resets => resets;

        public void Reset()
        {
            counter = 0x7F;
            active = false;
            cfr = 0x7F;
            sr = 0;
            generation++;
            IRQ.Unset();
        }

        public uint ReadDoubleWord(long offset)
        {
            switch(offset)
            {
            case 0x00: return (active ? 0x80u : 0u) | counter;
            case 0x04: return cfr;
            case 0x08: return sr;
            default: return 0;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            switch(offset)
            {
            case 0x00:
                if(active && counter > (cfr & 0x7F))
                {
                    this.Log(LogLevel.Info, "WWDG refreshed outside the window: reset");
                    DoReset();
                    return;
                }
                counter = value & 0x7F;
                if((value & 0x80) != 0 && !active)
                {
                    active = true;
                    Schedule(generation);
                }
                break;
            case 0x04: cfr = value & 0x3FF; break;
            case 0x08:
                sr &= value;
                IRQ.Set((sr & 1) != 0 && (cfr & EWI) != 0);
                break;
            default: break;
            }
        }

        private void Schedule(ulong gen)
        {
            var wdgtb = (int)((cfr >> 7) & 3);
            var tickUs = 4096UL * (1UL << wdgtb) * 1000000UL / Pclk1Hz;
            machine.ScheduleAction(TimeInterval.FromMicroseconds(tickUs == 0 ? 1 : tickUs), _ => Tick(gen));
        }

        private void Tick(ulong gen)
        {
            if(!active || gen != generation)
            {
                return;
            }
            counter = (counter - 1) & 0x7F;
            if(counter == 0x40 && (cfr & EWI) != 0)
            {
                sr |= 1;
                IRQ.Set();
            }
            if(counter == 0x3F)
            {
                this.Log(LogLevel.Info, "WWDG counter reached 0x3F: reset");
                DoReset();
                return;
            }
            Schedule(gen);
        }

        private void DoReset()
        {
            resets++;
            active = false;
            generation++;
            machine.RequestReset();
        }

        private const uint EWI = 1u << 9;
        private readonly IMachine machine;
        private uint counter;
        private uint cfr;
        private uint sr;
        private bool active;
        private ulong generation;
        private ulong resets;
    }
}
