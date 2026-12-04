#ifndef ANIME_IME_ASSET
#error ANIME_IME_ASSET must name the packed dictionary
#endif

__asm__(".pushsection .rodata.anime_ime, \"a\", @progbits\n"
        ".balign 4\n"
        ".global anime_ime_data\n"
        "anime_ime_data:\n"
        ".incbin \"" ANIME_IME_ASSET "\"\n"
        ".popsection\n");
