/*
  MCU tables for STM32N6: DEV_ID as in DBGMCU_IDCODE (RM0486 78), REV_ID the boot ROM's
  revision word (ST's HAL_GetREVID), as get_mcu_id() reports them (ES0620 ES_6)
 */

#if defined(STM32N6)

#define STM32_UNKNOWN 0
#define STM32_N6      0x486

mcu_des_t mcu_descriptions[] = {
    { STM32_UNKNOWN,     "STM32N6???"},
    { STM32_N6,          "STM32N6x5/x7"},
};

// silicon cut 1.0, 1.1 and 2.0
const mcu_rev_t silicon_revs[] = {
    {0x0100, '1'},
    {0x0101, '1'},
    {0x0200, '2'},
};

#endif // STM32N6
