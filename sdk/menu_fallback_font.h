/* SPDX-License-Identifier: MIT */
#ifndef Z72_MENU_FALLBACK_FONT_H
#define Z72_MENU_FALLBACK_FONT_H

static inline void z72_menu_fallback_prepare(struct z72_golden_font *font,
                                      void *(*copy)(void *,const void *,z72_u32),
                                      z72_u32 stock_style,z72_u32 latin_style)
{
    const unsigned char (*latin)[8]=(const unsigned char (*)[8])font->groups[latin_style];
    copy(font->fallback_latin,font->groups[stock_style],sizeof(font->fallback_latin));
    /* Japanese and Korean use English for these extension labels. */
    font->fallback_latin[0][0]=font->group[0][0]=latin[0][0];
    font->fallback_latin[10][0]=font->group[10][0]=latin[10][0];
    copy(font->fallback_cjk,font->fallback_latin,sizeof(font->fallback_cjk));
    /* The stock English face also covers the ellipsis in calibration status. */
    font->fallback_cjk[0][0]=font->fallback_cjk[10][0]=font->fallback_cjk[1][0];
    font->fallback_cjk[8][0]=font->fallback_cjk[9][0]=Z72_FALLBACK_FACE;
    font->groups[Z72_FALLBACK_LATIN_STYLE]=font->fallback_latin[0];
    font->groups[Z72_FALLBACK_CJK_STYLE]=font->fallback_cjk[0];
    font->classes[Z72_FALLBACK_LATIN_STYLE]=font->classes[Z72_FALLBACK_CJK_STYLE]=font->classes[stock_style];

    unsigned char *data=font->fallback_font;
    unsigned char *map=data+Z72_GOLDEN_HEADER,*index=data+Z72_FALLBACK_INDEX;
    font->faces[Z72_FALLBACK_FACE]=data;
    font->sizes[Z72_FALLBACK_FACE]=sizeof(font->fallback_font);
    copy(data,(const void *)0x109e2fe2u,Z72_GOLDEN_HEADER);
    z72_font_write32(data+0x28,Z72_GOLDEN_HEADER);
    z72_font_write32(data+0x2c,Z72_FALLBACK_INDEX);
    z72_font_write32(data+0x30,Z72_FALLBACK_OUTLINES);
    for (z72_u32 field=0x34;field<Z72_GOLDEN_HEADER;field+=4)
        z72_font_write32(data+field,0);

    /* One sorted Unicode map and one run of 16-bit outline offsets. */
    map[0]=1;
    map[1]=0;
    z72_font_write32(map+2,6);
    z72_font_write16(map+6,Z72_FALLBACK_GLYPHS);
    z72_font_write16(index,1);
    z72_font_write16(index+2,0);
    z72_font_write32(index+4,0);
    z72_font_write16(index+8,Z72_FALLBACK_GLYPHS+1);
    z72_u32 offset=0;
    for (z72_u32 i=0;i<Z72_FALLBACK_GLYPHS;++i) {
        const struct z72_menu_glyph *glyph=&z72_fallback_glyphs[i];
        unsigned char *entry=map+8+i*6;
        z72_font_write16(entry,glyph->character);
        z72_font_write16(entry+2,i);
        z72_font_write16(entry+4,i!=0);
        z72_font_write16(index+10+i*2,offset);
        copy(data+Z72_FALLBACK_OUTLINES+offset,(const void *)glyph->address,glyph->bytes);
        offset+=glyph->bytes;
    }
    z72_font_write16(index+10+Z72_FALLBACK_GLYPHS*2,offset);
}

static inline unsigned char z72_menu_fallback_style(unsigned char style,z72_u32 stock_style,
                                     z72_u32 language,const unsigned short *label,z72_u32 length)
{
    if (style!=stock_style && style!=Z72_FALLBACK_LATIN_STYLE) return style;
    const unsigned short *missing;
#ifdef Z72_TRAP_FOCUS
#define Z72_TRAP_FOCUS_MISSING u"陷阱"
#else
#define Z72_TRAP_FOCUS_MISSING u""
#endif
    switch (language) {
    case 0: missing=u"jq"; break;
    case 8: missing=u"Y厂混鸟界…敛析志击捷" Z72_TRAP_FOCUS_MISSING; break;
    case 9: missing=u"Y廠混跟逾齊鳥…信斂誌展捷擊" Z72_TRAP_FOCUS_MISSING; break;
    case 10: missing=u"Yjqw"; break;
    default: return style;
    }
#undef Z72_TRAP_FOCUS_MISSING
    for (z72_u32 i=0;i<length;++i)
        for (const unsigned short *ch=missing;*ch;++ch)
            if (*ch==label[i])
                return language==8 || language==9 ? Z72_FALLBACK_CJK_STYLE : Z72_FALLBACK_LATIN_STYLE;
    return style;
}

#endif
