7z decoder of the LZMA SDK 25.00 by Igor Pavlov (https://www.7-zip.org/sdk.html).

The files in src/ are copied from C/ of the SDK, as shipped with puNES in
src/extra/7z2500. Every one of them states in its header that it is in the public domain.

Changed: 7zDec.c allocates the PPMd state (about 17 KB) instead of putting it on the stack.

p4x-nes uses them to open .7z ROM archives (main/emu/rom_archive.cpp).
