# Adds the save states' brackets to wut's linker script (wut.ld): the decompilation's mutable
# globals, .data and .bss of every src/ object, each in one range, as linux/save-state-brackets.ld
# and vita/mzm-vita.ld have them. tools/gen_state_vars.py reads them after the link and stops the
# build when they are missing (docs/3ds-save-states.md). They go inside wut's own .data and .bss,
# so the RPX keeps its usual sections.
/^   \.data : {/a\
      __ss_data_start = .;\
      *root/src/*.o(.data .data.* .sdata .sdata.*)\
      *root/src/*/*.o(.data .data.* .sdata .sdata.*)\
      *root/src/*/*/*.o(.data .data.* .sdata .sdata.*)\
      *root/src/*.o(iwram_data)\
      *root/src/*/*.o(iwram_data)\
      *root/src/*/*/*.o(iwram_data)\
      __ss_data_end = .;
/^   \.bss (NOLOAD) : {/a\
      __ss_bss_start = .;\
      *root/src/*.o(.bss .bss.* .sbss .sbss.* COMMON .scommon)\
      *root/src/*/*.o(.bss .bss.* .sbss .sbss.* COMMON .scommon)\
      *root/src/*/*/*.o(.bss .bss.* .sbss .sbss.* COMMON .scommon)\
      __ss_bss_end = .;
