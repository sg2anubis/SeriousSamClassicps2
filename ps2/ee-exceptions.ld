/* The EE SDK script leaves .eh_frame as an orphan. Preserve unwind metadata
   when the probe discards unused engine sections, including the CRT markers. */
SECTIONS
{
  .eh_frame ALIGN(8) : { KEEP(*(.eh_frame)) }
}
INSERT BEFORE .gcc_except_table;
