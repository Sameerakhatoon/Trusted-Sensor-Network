// SPDX-License-Identifier: Apache-2.0
//
// STM32F4 ADC1 stub for Renode (spec section 7.3, RN-ADC-01). Renode's
// STM32F4 platform has no ADC; its generic STM32_ADC has no DMA request or
// external trigger. This model covers what the bm_adc driver uses, from the
// RM0090 ADC register map: SR (EOC, OVR), CR1 (SCAN, OVRIE), CR2 (ADON, DMA,
// DDS, EXTEN, SWSTART), SMPR1/2, SQR1 (L) and SQR3 (SQ1 to SQ3), DR, and the
// common CCR at +0x304.
//
// It tests the driver's logic and DMA path, never analog behaviour. Channel
// values are scripted (SetChannelValue). The external trigger is modelled by
// an internal timer at TriggerHz (TIM8 TRGO at 100 Hz in the firmware);
// the timer configuration itself is not inspected. Each conversion raises
// DMARequest; a conversion that finds DR unread raises OVR.
using System;
using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Analog
{
    public class BmStm32F4Adc : IDoubleWordPeripheral, IWordPeripheral, IKnownSize
    {
        public BmStm32F4Adc(IMachine machine)
        {
            this.machine = machine;
            IRQ = new GPIO();
            DMARequest = new GPIO();
            Reset();
        }

        public long Size => 0x400;
        public GPIO IRQ { get; }
        public GPIO DMARequest { get; }
        public uint TriggerHz { get; set; } = 100;
        public ulong Scans => scans;

        public void SetChannelValue(uint channel, uint value)
        {
            if(channel < values.Length)
            {
                values[channel] = value & 0xFFF;
            }
        }

        public void Reset()
        {
            sr = cr1 = cr2 = smpr1 = smpr2 = sqr1 = sqr3 = dr = ccr = 0;
            drUnread = false;
            running = false;
            values[1] = 2048;  // potentiometer at mid scale
            values[16] = 940;  // about 25 degC with the default calibration words
            values[17] = 1489; // Vrefint at VDDA = 3.3 V
            IRQ.Unset();
            DMARequest.Unset();
        }

        public uint ReadDoubleWord(long offset)
        {
            switch(offset)
            {
            case 0x00: return sr;
            case 0x04: return cr1;
            case 0x08: return cr2;
            case 0x0C: return smpr1;
            case 0x10: return smpr2;
            case 0x2C: return sqr1;
            case 0x34: return sqr3;
            case 0x4C:
                drUnread = false;
                sr &= ~EOC;
                return dr;
            case 0x304: return ccr;
            default: return 0;
            }
        }

        // The DMA reads DR with half-word accesses (PSIZE 16 bits); route them
        // through the word registers so a DMA read clears EOC like a CPU read.
        public ushort ReadWord(long offset)
        {
            var v = ReadDoubleWord(offset & ~3L);
            return (ushort)(((offset & 2) != 0) ? (v >> 16) : v);
        }

        public void WriteWord(long offset, ushort value)
        {
            WriteDoubleWord(offset & ~3L, value);
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            switch(offset)
            {
            case 0x00:
                sr &= value; // rc_w0 flags
                UpdateIrq();
                break;
            case 0x04: cr1 = value; break;
            case 0x08:
                cr2 = value & ~SWSTART;
                if((value & SWSTART) != 0 && (cr2 & ADON) != 0)
                {
                    RunSequence();
                }
                UpdateTrigger();
                break;
            case 0x0C: smpr1 = value; break;
            case 0x10: smpr2 = value; break;
            case 0x2C: sqr1 = value; break;
            case 0x34: sqr3 = value; break;
            case 0x304: ccr = value; break;
            default:
                this.Log(LogLevel.Noisy, "ADC write to unmodelled offset 0x{0:X}", offset);
                break;
            }
        }

        private void UpdateTrigger()
        {
            var want = (cr2 & ADON) != 0 && ((cr2 >> 28) & 3) != 0 && TriggerHz > 0;
            if(want && !running)
            {
                running = true;
                Schedule();
            }
            else if(!want)
            {
                running = false;
            }
        }

        private void Schedule()
        {
            machine.ScheduleAction(TimeInterval.FromMicroseconds(1000000UL / TriggerHz), _ => Trigger());
        }

        private void Trigger()
        {
            if(!running)
            {
                return;
            }
            RunSequence();
            Schedule();
        }

        private void RunSequence()
        {
            var length = (int)((sqr1 >> 20) & 0xF) + 1;
            for(var i = 0; i < length && i < 6; i++)
            {
                var ch = (int)((sqr3 >> (5 * i)) & 0x1F);
                if(drUnread && (cr2 & DMA) != 0)
                {
                    sr |= OVR; // the DMA did not read the last result in time
                    UpdateIrq();
                    return;
                }
                dr = values[ch];
                drUnread = true;
                sr |= EOC | STRT;
                if((cr2 & DMA) != 0)
                {
                    DMARequest.Blink();
                }
            }
            scans++;
        }

        private void UpdateIrq()
        {
            IRQ.Set((sr & OVR) != 0 && (cr1 & OVRIE) != 0);
        }

        private const uint EOC = 1u << 1;
        private const uint STRT = 1u << 4;
        private const uint OVR = 1u << 5;
        private const uint OVRIE = 1u << 26;
        private const uint ADON = 1u << 0;
        private const uint DMA = 1u << 8;
        private const uint SWSTART = 1u << 30;

        private readonly IMachine machine;
        private readonly uint[] values = new uint[19];
        private uint sr, cr1, cr2, smpr1, smpr2, sqr1, sqr3, dr, ccr;
        private bool drUnread;
        private bool running;
        private ulong scans;
    }
}
