/* ArduPilot hot code (Tools/scripts/esp32_iram_place.py --prefix .ap_iram) goes after IDF's IRAM
   code, so IDF's handlers stay within jump range of the exception vectors */
SECTIONS
{
  .iram0.ap_text :
  {
    . = ALIGN(4);
    *(.ap_iram .ap_iram.*)
  } > iram0_0_seg
}
INSERT AFTER .iram0.text;
