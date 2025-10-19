*** Settings ***
Test Timeout      3 minutes
Documentation     M4e: SPI and the LIS3DSH model, I2C with the BME280 model, NACK handling
...               and the recovery ladder against an injected stuck SDA (spec 7.3).
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Test Cases ***
RN-SPI-01 SPI1 Mode 3 At /16 And WHO_AM_I From The LIS3DSH Model
    [Documentation]    BM-SPI-01: CR1 = MSTR, SSM, SSI, BR 011 (/16), CPOL, CPHA (0x31F);
    ...                the polled path reads WHO_AM_I 0x3F through tests/renode/models/BmLis3dsh.cs.
    ${r}=    Run On Target Test    spi_whoami
    Should Be Equal    ${r}    3f011f030000

RN-ACC-01 Backend Selection And Data-Ready Bursts
    [Documentation]    BM-ACC-01, BM-ACC-03, BM-ACC-04: the LIS3DSH backend is chosen, the model
    ...                raises data ready at 100 Hz on PE0, each EXTI0 starts a DMA burst, and the
    ...                converted sample follows the model (16667 counts is 1000 mg; 5000 is 300 mg).
    ${info}=    Get Info
    Should Be Equal    ${info}[accelerometer]    LIS3DSH
    Execute Command    sysbus.spi1.lis3dsh X 5000
    Execute Command    sysbus.spi1.lis3dsh Y -5000
    Sleep    1s
    ${a}=    Run On Target Test    acc_sample
    ${n}=    Evaluate    int.from_bytes(bytes.fromhex('${a}')[0:4], 'little')
    ${x}=    Evaluate    int.from_bytes(bytes.fromhex('${a}')[4:6], 'little', signed=True)
    ${y}=    Evaluate    int.from_bytes(bytes.fromhex('${a}')[6:8], 'little', signed=True)
    ${z}=    Evaluate    int.from_bytes(bytes.fromhex('${a}')[8:10], 'little', signed=True)
    Should Be True    ${n} > 20    samples ${n}
    Should Be Equal As Integers    ${x}    300
    Should Be Equal As Integers    ${y}    -300
    Should Be Equal As Integers    ${z}    1000

RN-I2C-01 BME280 Chip ID With A Repeated Start
    [Documentation]    BM-I2C-02, BM-I2C-03: write 0xD0 then read one byte with a repeated START
    ...                through the interrupt state machine; the model answers 0x60.
    ${r}=    Proto Request    0x12    760101d0    timeout=10
    Should Be Equal    ${r}[0]    OK
    Should Be Equal    ${r}[1]    60

RN-I2C-02 No Device At 0x55 Returns NACK
    [Documentation]    BM-I2C-05: address NACK, STOP, no recovery.
    ${r}=    Run On Target Test    i2c_probe    55    timeout=10
    Should Be Equal    ${r}    fd
    ${s}=    Get Stats
    Should Be True    ${s}[${5}][1] >= 1    nacks
    Should Be Equal As Integers    ${s}[${5}][8]    0    give_ups

RN-BME-01 Compensated Readings Follow The Model
    [Documentation]    BM-BME-01, BM-BME-05: forced-mode measurement compensated by the
    ...                integer formulas: 25.00 degC, 60 percent RH, and pressure within the
    ...                model's rounding. The model's raw-value inversion is accurate only near
    ...                its default setting (1000 gives 999084 Pa; 100 gives 51566 Pa), so the
    ...                test uses 1000; the formulas themselves are checked against the
    ...                datasheet example in UT-BME-03 (docs/emulator-vs-hardware.md).
    Execute Command    sysbus.i2c1.bme280 Temperature 25
    Execute Command    sysbus.i2c1.bme280 Humidity 60
    Execute Command    sysbus.i2c1.bme280 Pressure 1000
    ${m}=    Run On Target Test    bme_measure    timeout=20
    ${t}=    Evaluate    int.from_bytes(bytes.fromhex('${m}')[0:4], 'little', signed=True)
    ${p}=    Evaluate    int.from_bytes(bytes.fromhex('${m}')[4:8], 'little') / 256
    ${h}=    Evaluate    int.from_bytes(bytes.fromhex('${m}')[8:12], 'little') / 1024
    Should Be Equal As Integers    ${t}    2500
    Should Be True    59.5 <= ${h} <= 60.5    humidity ${h}
    Should Be True    997000 <= ${p} <= 1003000    pressure ${p}

RN-I2C-03 Stuck SDA Runs The Recovery Ladder And Recovers
    [Documentation]    BM-I2C-08, BM-I2C-09 through the I2C fault-injection hook: SDA (PB9) is held
    ...                low from the monitor, the transfer times out and the ladder runs SWRST and the
    ...                bus clear; once SDA is released the next transfer succeeds. Renode's GPIO model
    ...                reads an open-drain pin as its output latch, not the wired-AND bus, so after
    ...                the bus clear SDA reads high and the ladder stops there; the give-up and
    ...                back-off steps are covered by UT-I2C-03 and, on a real stuck bus, FI-I2C-02.
    Execute Command    python "import sys; sys.bm_sda_stuck = True"
    Execute Command    sysbus.gpioPortB OnGPIO 9 false
    ${r}=    Run On Target Test    i2c_probe    76    timeout=20    expect=${EMPTY}
    ${s}=    Get Stats
    Should Be True    ${s}[${5}][5] >= 1    swrst recoveries
    Should Be True    ${s}[${5}][6] >= 1    bus clears
    Should Be True    ${s}[${5}][2] >= 1    timeouts
    Execute Command    python "import sys; sys.bm_sda_stuck = False"
    Execute Command    sysbus.gpioPortB OnGPIO 9 true
    Sleep    3s
    ${r}=    Proto Request    0x12    760101d0    timeout=10
    Should Be Equal    ${r}[1]    60
