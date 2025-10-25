// SPDX-License-Identifier: Apache-2.0
//
// STM32F4 SYSCFG model for Renode, the EXTI line multiplexer (difference 22:
// Renode's stm32f4 platform has no SYSCFG and wires pin n of every GPIO port
// straight to EXTI line n). From the RM0090 SYSCFG chapter:
//   MEMRMP   0x00  memory remap (stored, no effect here)
//   PMC      0x04  peripheral mode configuration (stored)
//   EXTICR1  0x08  EXTI0 to EXTI3 source port, 4 bits each (0 = port A ... 10 = port K)
//   EXTICR2  0x0C  EXTI4 to EXTI7
//   EXTICR3  0x10  EXTI8 to EXTI11
//   EXTICR4  0x14  EXTI12 to EXTI15
//   CMPCR    0x20  compensation cell: READY (bit 8) follows CMP_PD (bit 0)
// GPIO inputs are numbered port * 16 + pin (port A = 0); outputs 0 to 15 go
// to EXTI lines 0 to 15. Each line forwards only the level of the pin its
// EXTICR field selects, as on silicon, so a pin held high on another port
// (for example CAN1 RX on PD0, recessive) no longer hides the edges of the
// selected one (the accelerometer INT1 on PE0). Changing a selection drives
// the line to the newly selected pin's level at once.
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.Miscellaneous
{
    public class BmStm32Syscfg : IDoubleWordPeripheral, IKnownSize, INumberedGPIOOutput, IGPIOReceiver
    {
        public BmStm32Syscfg()
        {
            var lines = new Dictionary<int, IGPIO>();
            for(var i = 0; i < Lines; i++)
            {
                lines[i] = new GPIO();
            }
            Connections = lines;
            Reset();
        }

        public IReadOnlyDictionary<int, IGPIO> Connections { get; }
        public long Size => 0x400;

        // EXTICR field of a line, for tests: the selected port number.
        public int SelectedPort(int line)
        {
            return (line >= 0 && line < Lines) ? Selected(line) : -1;
        }

        public void Reset()
        {
            memrmp = 0;
            pmc = 0;
            cmpcr = 0;
            for(var i = 0; i < exticr.Length; i++)
            {
                exticr[i] = 0;
            }
            for(var i = 0; i < Lines; i++)
            {
                Update(i);
            }
        }

        public uint ReadDoubleWord(long offset)
        {
            switch(offset)
            {
            case 0x00: return memrmp;
            case 0x04: return pmc;
            case 0x08: case 0x0C: case 0x10: case 0x14: return exticr[(offset - 0x08) / 4];
            case 0x20: return cmpcr | (((cmpcr & 1) != 0) ? 0x100u : 0u);
            default: return 0;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            switch(offset)
            {
            case 0x00: memrmp = value & 0x7; break;
            case 0x04: pmc = value & 0x00800000; break;
            case 0x08: case 0x0C: case 0x10: case 0x14:
                var idx = (int)((offset - 0x08) / 4);
                exticr[idx] = value & 0xFFFF;
                for(var k = 0; k < 4; k++)
                {
                    Update((idx * 4) + k);
                }
                break;
            case 0x20: cmpcr = value & 0x1; break;
            default: break;
            }
        }

        public void OnGPIO(int number, bool value)
        {
            if(number < 0 || number >= Ports * Lines)
            {
                return;
            }
            pins[number] = value;
            var line = number % Lines;
            if(number / Lines == Selected(line))
            {
                Connections[line].Set(value);
            }
        }

        private int Selected(int line)
        {
            return (int)((exticr[line / 4] >> ((line % 4) * 4)) & 0xF);
        }

        private void Update(int line)
        {
            var port = Selected(line);
            var level = port < Ports && pins[(port * Lines) + line];
            Connections[line].Set(level);
        }

        private const int Lines = 16;
        private const int Ports = 11;
        private readonly bool[] pins = new bool[Ports * Lines];
        private readonly uint[] exticr = new uint[4];
        private uint memrmp;
        private uint pmc;
        private uint cmpcr;
    }
}
