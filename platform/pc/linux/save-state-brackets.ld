/* The save states' brackets for the Linux build (platform/pc/Makefile): the decompilation's
 * mutable globals, .data and .bss, each in one range, __ss_data_start..__ss_data_end and
 * __ss_bss_start..__ss_bss_end, as platform/3ds/3dsx.ld and platform/pc/vita/mzm-vita.ld have
 * them. tools/gen_state_vars.py reads them after the link (docs/3ds-save-states.md). INSERT keeps
 * ld's own script for everything else. */
SECTIONS
{
  .ss_data :
  {
    __ss_data_start = .;
    *root/src/*.o(.data .data.*)
    *root/src/*/*.o(.data .data.*)
    *root/src/*/*/*.o(.data .data.*)
    *root/src/*.o(iwram_data)
    *root/src/*/*.o(iwram_data)
    *root/src/*/*/*.o(iwram_data)
    __ss_data_end = .;
  }
}
INSERT BEFORE .data;

SECTIONS
{
  .ss_bss (NOLOAD) :
  {
    __ss_bss_start = .;
    *root/src/*.o(.bss .bss.*)
    *root/src/*/*.o(.bss .bss.*)
    *root/src/*/*/*.o(.bss .bss.*)
    *root/src/*.o(COMMON)
    *root/src/*/*.o(COMMON)
    *root/src/*/*/*.o(COMMON)
    __ss_bss_end = .;
  }
}
INSERT BEFORE .bss;
