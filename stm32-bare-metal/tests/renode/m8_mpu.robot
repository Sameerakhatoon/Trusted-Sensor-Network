*** Settings ***
Test Timeout      3 minutes
Documentation     M8e: MPU regions as programmed (spec 7.3, RN-MPU-01). Guard, NULL and XN
...               behaviour is exercised by the fault tests in m2_faults.robot.
Resource          common.resource
Test Setup        Start Node And Connect
Test Teardown     Stop Node

*** Test Cases ***
RN-MPU-01 Region Table Matches Section 6.24
    [Documentation]    BM-MPU-01 to BM-MPU-04: flash read-only executable, SRAM and CCM read/write
    ...                XN, peripherals privileged device XN, .ramfunc read-only executable, NULL
    ...                and stack guards no access; RBAR reads back base and region number.
    ${r}=    Run On Target Test    mpu_regions
    ${b}=    Evaluate    bytes.fromhex('${r}')
    ${regs}=    Evaluate    [(int.from_bytes($b[8*i:8*i+4], 'little'), int.from_bytes($b[8*i+4:8*i+8], 'little')) for i in range(8)]
    Log    ${regs}
    Should Be Equal    ${regs}[0]    ${{(0x08000000, 0x06020027)}}
    Should Be Equal    ${regs}[1]    ${{(0x20000001, 0x13070021)}}
    Should Be Equal    ${regs}[2]    ${{(0x10000002, 0x1303001F)}}
    Should Be Equal    ${regs}[3]    ${{(0x40000003, 0x11050039)}}
    Should Be Equal    ${regs}[5]    ${{(0x20000005, 0x06070013)}}
    Should Be Equal    ${regs}[6]    ${{(0x00000006, 0x10000013)}}
    Should Be Equal    ${regs}[7]    ${{(0x1000DF07, 0x1003000F)}}
