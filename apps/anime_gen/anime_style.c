#include "anime_style.h"
#include "anime_board.h"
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
    {"画风  冷峻线条","@sharp",
     "Japanese anime game illustration with natural adult proportions, sharp angular facial features, narrow eyes and a composed gaze. Crisp linework and cool directional lighting."},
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

static int prefix_prompt(const char *description,char *prompt,size_t capacity)
{
    const char generic[]="anime illustration, ";
    const char *body=prompt;
    if(!strncmp(body,generic,sizeof(generic)-1))body+=sizeof(generic)-1;
    size_t n=strlen(body),prefix=strlen(description);
    if(!n){
        if(prefix>=capacity)return -1;
        memcpy(prompt,description,prefix+1);
        return 0;
    }
    int needs_period=strchr(".!?",body[n-1])==NULL;
    if(prefix+1+n+(size_t)needs_period+1>capacity)return -1;
    memmove(prompt+prefix+1,body,n+1);
    memcpy(prompt,description,prefix);
    prompt[prefix]=' ';
    char *first=prompt+prefix+1;
    if(*first>='a' && *first<='z')*first=(char)(*first-'a'+'A');
    if(needs_period){first[n]='.';first[n+1]='\0';}
    return 0;
}

int anime_style_apply(unsigned style,char *prompt,size_t capacity)
{
    if(style>=ANIMA_STYLE_COUNT || !prompt || !capacity)return -1;
    size_t length=strnlen(prompt,capacity);
    if(!length || length==capacity)return -1;
    if(style && !strcmp(prompt,"anime illustration, "))return -1;
    return style==ANIMA_STYLE_DEFAULT?0:prefix_prompt(styles[style].description,prompt,capacity);
}

static int phrase_is(const char *text,size_t length,const char *phrase)
{
    return strlen(phrase)==length && !memcmp(text,phrase,length);
}

static unsigned style_clause(const char *text,size_t length)
{
    static const struct {const char *phrase;unsigned style;} phrases[]={
        {"画风冷帅气",ANIMA_STYLE_SHARP},{"画风冷峻帅气",ANIMA_STYLE_SHARP},
        {"冷帅气",ANIMA_STYLE_SHARP},{"冷峻帅气",ANIMA_STYLE_SHARP},
        {"画风冷峻",ANIMA_STYLE_SHARP},{"画风清冷",ANIMA_STYLE_COOL},
        {"电影光影",ANIMA_STYLE_CINEMATIC},{"画风电影光影",ANIMA_STYLE_CINEMATIC},
        {"画风手绘水彩",ANIMA_STYLE_WATERCOLOR},{"画风冷色海报",ANIMA_STYLE_POSTER},
    };
    for(size_t i=0;i<sizeof(phrases)/sizeof(phrases[0]);i++)
        if(phrase_is(text,length,phrases[i].phrase))return phrases[i].style;
    return ANIMA_STYLE_DEFAULT;
}

static const struct {unsigned bit;const char *visual;const char *terms[10];} exclusions[]={
    {ANIME_AVOID_CUTE,"mature character design, natural adult proportions",{"可爱","可爱风格","萌系","萌系风格","Q版","q版","娃娃脸","cute","chibi"}},
    {ANIME_AVOID_ROUND_FACE,"angular jawline",{"圆脸","圆圆的脸","圆润的脸","round face"}},
    {ANIME_AVOID_BIG_EYES,"narrow eyes",{"大眼","大眼睛","圆眼睛","big eyes","round eyes"}},
    {ANIME_AVOID_SMILE,"composed expression",{"笑","笑容","微笑","笑脸","smile","smiling"}},
    {ANIME_AVOID_BUSY_BACKGROUND,"uncluttered background",{"杂乱背景","杂乱的背景","背景杂乱","busy background"}},
    {ANIME_AVOID_SOFT_PAINT,"crisp ink lines, defined shadow edges",{"吉卜力","吉卜力风格","水彩","水彩风格","柔和画风","watercolor"}},
    {ANIME_AVOID_WARM,"cool colors",{"暖色","暖色调","偏暖","warm colors"}},
    {ANIME_AVOID_PEOPLE,"scenery, no humans",{"人物","人","human figures","people"}},
};

static const char *negative_body(const char *text,size_t length)
{
    static const char *const prefixes[]={"也不要","不想要","不要","避免","排除","别用","别画"};
    for(size_t i=0;i<sizeof(prefixes)/sizeof(prefixes[0]);i++){
        size_t n=strlen(prefixes[i]);
        if(n<=length && !memcmp(text,prefixes[i],n))return text+n;
    }
    return NULL;
}

static void add_exclusions(const char *p,const char *end,unsigned *mask,unsigned *unmapped)
{
    do {
        const char *stop=p;
        while(stop<end && strncmp(stop,"和",3) && strncmp(stop,"与",3) && strncmp(stop,"及",3) &&
              strncmp(stop,"以及",6) && strncmp(stop,"、",3) && *stop!='/')stop++;
        const char *first=p,*last=stop;
        while(first<last && (*first==' ' || *first=='\t'))first++;
        while(last>first && (last[-1]==' ' || last[-1]=='\t'))last--;
        unsigned match=0;
        for(size_t row=0;row<sizeof(exclusions)/sizeof(exclusions[0]);row++)
            for(size_t t=0;t<sizeof(exclusions[row].terms)/sizeof(exclusions[row].terms[0]) && exclusions[row].terms[t];t++)
                if(phrase_is(first,(size_t)(last-first),exclusions[row].terms[t]))
                    match=exclusions[row].bit;
        *mask|=match;
        if(!match)++*unmapped;
        if(stop==end)break;
        p=stop+(*stop=='/'?1:!strncmp(stop,"以及",6)?6:3);
    } while(p<=end);
}

static size_t clause_separator(const char *p)
{
    if(strchr(",;\n\r!?",*p))return 1;
    static const char *const punctuation[]={"，","。","；","！","？"};
    for(size_t i=0;i<sizeof(punctuation)/sizeof(punctuation[0]);i++)
        if(!strncmp(p,punctuation[i],3))return 3;
    return 0;
}

int anime_compose_prompt(const char *root,const char *input,unsigned *style,unsigned exclude,int keep_style,
                         char *output,unsigned capacity,unsigned *unmapped)
{
    char subject[512];
    if(*style>=ANIMA_STYLE_COUNT || !capacity || strnlen(input,sizeof(subject))==sizeof(subject))return -1;

    unsigned explicit_style=ANIMA_STYLE_DEFAULT,unknown=0;
    size_t used=0;
    const char *separator=NULL;
    size_t separator_size=0;
    for(const char *p=input;*p;){
        const char *end=p;
        size_t skip=0;
        while(*end && !(skip=clause_separator(end)))end++;
        const char *first=p,*last=end;
        while(first<last && (*first==' ' || *first=='\t'))first++;
        while(last>first && (last[-1]==' ' || last[-1]=='\t'))last--;
        const char *phrase_end=last>first && last[-1]=='.'?last-1:last;
        size_t length=(size_t)(phrase_end-first);
        unsigned wanted=style_clause(first,length);
        const char *negative=negative_body(first,length);
        if(wanted)explicit_style=wanted;
        else if(negative)add_exclusions(negative,phrase_end,&exclude,&unknown);
        else if(first<last){
            if(separator_size){
                memcpy(subject+used,separator,separator_size);
                used+=separator_size;
            }
            const char *start=used?p:first;
            memcpy(subject+used,start,(size_t)(last-start));
            used+=(size_t)(last-start);
            separator=end;
            separator_size=skip;
        }
        p=end+skip;
    }
    if(unmapped)*unmapped=unknown;
    if(!explicit_style && !exclude && !unknown){
        if(anime_prompt(root,input,output,capacity))return -1;
        return anime_style_apply(*style,output,capacity)?-2:0;
    }

    subject[used]='\0';
    output[0]='\0';
    if(used && anime_prompt(root,subject,output,capacity))return -1;
    if(explicit_style && !keep_style)*style=explicit_style;
    if(*style==ANIMA_STYLE_WATERCOLOR && (exclude&ANIME_AVOID_SOFT_PAINT))*style=ANIMA_STYLE_DEFAULT;
    if(*style==ANIMA_STYLE_SHARP)
        exclude&=~(ANIME_AVOID_CUTE|ANIME_AVOID_ROUND_FACE|ANIME_AVOID_BIG_EYES|ANIME_AVOID_SMILE|ANIME_AVOID_SOFT_PAINT|ANIME_AVOID_WARM);
    char visual[228]="";
    size_t at=0;
    for(size_t i=0;i<sizeof(exclusions)/sizeof(exclusions[0]);i++){
        if(!(exclude&exclusions[i].bit))continue;
        if(at){memcpy(visual+at,", ",2);at+=2;}
        size_t length=strlen(exclusions[i].visual);
        if(at+length+2>sizeof(visual))return -2;
        memcpy(visual+at,exclusions[i].visual,length);at+=length;
    }
    if(at){
        visual[at++]='.';visual[at]='\0';
        if(prefix_prompt(visual,output,capacity))return -2;
    }
    if(!output[0] && !*style)return -1;
    if(*style){
        const char *description=styles[*style].description;
        if(*style==ANIMA_STYLE_CINEMATIC && (exclude&ANIME_AVOID_WARM))
            description="Cinematic anime film still, cool gray palette, dramatic backlight and atmospheric perspective.";
        if(prefix_prompt(description,output,capacity))return -2;
    }
    return 0;
}

int anima_style_prompt(const char *root,const char *input,unsigned style,char *output,unsigned capacity)
{
    return anime_compose_prompt(root,input,&style,0,0,output,capacity,NULL);
}
