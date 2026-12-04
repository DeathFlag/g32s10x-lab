#include "anime_style.h"
#include <string.h>

static const struct {const char *label,*command,*description;} styles[]={
    {"画风  模型默认","",""},
    {"画风  清冷角色","@cool",
     "Semi-realistic anime game illustration, cool beauty, delicate linework, soft tonal shading."},
    {"画风  电影光影","@cinematic",
     "Cinematic anime film still, semi-realistic anime illustration, painterly lighting, delicate restrained linework, soft tonal transitions. Muted warm gray, charcoal and amber palette, diffuse backlight, atmospheric perspective, subtle film grain."},
    {"画风  清透学园","@academy",
     "Blue Archive, Japanese mobile game key visual, polished anime character illustration, delicate colored line art, softly blended painterly shadows, luminous cyan and ice blue highlights, finely painted hair strands, sparkling reflected light, fresh airy colors."},
    {"画风  手绘水彩","@watercolor",
     "Traditional media, watercolor painting, colored pencil line art on textured cold-press paper. Transparent watercolor washes, visible pigment granulation, wet-on-wet blue shadows, a few dry-brush details, soft lost edges, pale sky blue and warm ochre, fine hand-drawn manga illustration."},
    {"画风  冷色海报","@poster",
     "Stylish Japanese action game poster, graphic anime illustration, bold angular ink shapes, hard-edged silhouettes, expressive black brushwork, strong chiaroscuro, electric cyan rim light, restrained crimson accents, dramatic graphic shadows, sleek confident mood."},
};

const char *anime_style_label(unsigned style)
{
    return styles[style<ANIMA_STYLE_COUNT?style:ANIMA_STYLE_DEFAULT].label;
}

unsigned anime_style_command(const char **subject)
{
    for(unsigned style=1;style<ANIMA_STYLE_COUNT;style++) {
        size_t n=strlen(styles[style].command);
        if(strncmp(*subject,styles[style].command,n) || ((*subject)[n] && (*subject)[n]!=' '))continue;
        *subject+=n;
        while(**subject==' ')(*subject)++;
        return style;
    }
    return ANIMA_STYLE_DEFAULT;
}

int anime_style_apply(unsigned style,char *prompt,size_t capacity)
{
    if(style>=ANIMA_STYLE_COUNT || !prompt || !capacity)return -1;
    size_t len=strnlen(prompt,capacity);
    if(!len || len==capacity)return -1;
    if(style==ANIMA_STYLE_DEFAULT)return 0;
    const char generic[]="anime illustration, ";
    const char *body=prompt;
    if(!strncmp(body,generic,sizeof(generic)-1))body+=sizeof(generic)-1;
    size_t n=strlen(body),prefix=strlen(styles[style].description);
    if(!n)return -1;
    int needs_period=strchr(".!?",body[n-1])==NULL;
    if(prefix+1+n+(size_t)needs_period+1>capacity)return -1;
    memmove(prompt+prefix+1,body,n+1);
    memcpy(prompt,styles[style].description,prefix);
    prompt[prefix]=' ';
    char *first=prompt+prefix+1;
    if(*first>='a' && *first<='z')*first=(char)(*first-'a'+'A');
    if(needs_period){first[n]='.';first[n+1]='\0';}
    return 0;
}
