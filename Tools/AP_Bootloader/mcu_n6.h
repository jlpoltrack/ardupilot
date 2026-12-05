/*
  MCU tables for STM32N6, DBGMCU_IDCODE DEV_ID and REV_ID (RM0486 78)
 */

#if defined(STM32N6)

#define STM32_UNKNOWN 0
#define STM32_N6      0x486

mcu_des_t mcu_descriptions[] = {
    { STM32_UNKNOWN,     "STM32N6???"},
    { STM32_N6,          "STM32N6x5/x7"},
};

const mcu_rev_t silicon_revs[] = {
    {0x1000, 'A'},
    {0x2000, 'B'},
};

#endif // STM32N6
