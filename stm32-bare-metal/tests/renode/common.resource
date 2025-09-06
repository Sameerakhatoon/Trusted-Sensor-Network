*** Settings ***
Documentation     Shared setup for the stm32-bare-metal Renode suites (spec section 7.3).
Library           BmProto.py

*** Variables ***
${ROOT}           ${CURDIR}/../..
${OVERLAY}        ${CURDIR}/bm-node.repl
${TYPES}          ${CURDIR}/models/bm_types.resc
${MODELS}         ${CURDIR}/models/bm_models.resc
${AGENT}          ${ROOT}/build/fw-debug/apps/test_agent.elf
${UART_PORT}      34561

*** Keywords ***
Create Node
    [Arguments]    ${elf}=${AGENT}    ${port}=${UART_PORT}    ${name}=node
    Execute Command    include @${TYPES}
    Execute Command    mach create "${name}"
    Execute Command    machine LoadPlatformDescription @${OVERLAY}
    Execute Command    include @${MODELS}
    Execute Command    sysbus LoadELF @${elf}
    Execute Command    emulation CreateServerSocketTerminal ${port} "term_${name}" false
    Execute Command    connector Connect sysbus.usart2 term_${name}
    Create Terminal Tester    sysbus.usart2    timeout=10    machine=${name}

Start Node And Connect
    [Arguments]    ${elf}=${AGENT}    ${port}=${UART_PORT}
    Create Node    ${elf}    ${port}
    Start Emulation
    Connect Proto    ${port}
    Wait For Console Text    test_agent ready    20

Stop Node
    Disconnect Proto
    Reset Emulation

Read Word
    [Arguments]    ${addr}
    ${v}=    Execute Command    sysbus ReadDoubleWord ${addr}
    ${v}=    Convert To Integer    ${v.strip()}
    RETURN    ${v}

Symbol Address
    [Arguments]    ${sym}
    ${v}=    Execute Command    sysbus GetSymbolAddress "${sym}"
    ${v}=    Convert To Integer    ${v.strip()}
    RETURN    ${v}

Register Should Be
    [Arguments]    ${addr}    ${mask}    ${expected}
    ${v}=    Read Word    ${addr}
    ${m}=    Evaluate    ${v} & ${mask}
    Should Be Equal As Integers    ${m}    ${expected}    register ${addr} masked ${mask}: 0x${v}
