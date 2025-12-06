# SPDX-License-Identifier: Apache-2.0
# Renode Python peripheral: ADC1 stub for the VREFINT measurement (RM0090
# s13). Every conversion is complete at once (EOC set) and returns
# sys.tsn_vref_raw, 1651 by default, which with VREFINT_CAL = 1501 reads as
# VDD = 3.0 V. A test lowers VDD by raising the raw value
# (python "import sys; sys.tsn_vref_raw = 1800" reads as 2.75 V).
import sys

if request.IsInit:
    if not hasattr(sys, "tsn_vref_raw"):
        sys.tsn_vref_raw = 1651
    sys.tsn_adc = {}
else:
    o = request.Offset
    if request.IsRead:
        if o == 0x00:
            request.Value = 0x02
        elif o == 0x4C:
            request.Value = sys.tsn_vref_raw
        else:
            request.Value = sys.tsn_adc.get(o, 0)
    elif request.IsWrite:
        sys.tsn_adc[o] = request.Value
