/* Added to VitaSDK's default linker script (INSERT): vita-elf-create appends the module's SCE data (about 5 KB) after the
   code segment, which must not reach the data segment, and the default script starts that at the next 64 KB boundary,
   which the code can end just before (1.3's did, 496 bytes short: "segment 1 overlaps"). 8 KB kept free after the code,
   the data segment at the boundary after them. */
SECTIONS
{
  . += 0x2000;
}
INSERT AFTER .note.openbsd.ident;
