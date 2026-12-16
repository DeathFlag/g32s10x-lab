// Single input for Display. VerifyVersion.ps1 guards all standalone copies.
#ifndef HUB_FILE_VERSION
#define HUB_RELEASE(f) f(1,0,16,0)
#define HUB_COMMA(a,b,c,d) a,b,c,d
#define HUB_FILE_VERSION HUB_RELEASE(HUB_COMMA)
#define HUB_STRING_INNER(x) #x
#define HUB_STRING(x) HUB_STRING_INNER(x)
#define HUB_DOTS(a,b,c,d) a.b.c.d
#define HUB_VERSION_STRING HUB_STRING(HUB_RELEASE(HUB_DOTS))
#ifndef RC_INVOKED
#define HUB_WIDEN_INNER(x) L##x
#define HUB_WIDEN(x) HUB_WIDEN_INNER(x)
#define HUB_DISPLAY_TEXT HUB_WIDEN(HUB_VERSION_STRING)
namespace hub {
inline constexpr unsigned short displayParts[]={HUB_FILE_VERSION};
inline constexpr unsigned displayHigh=(displayParts[0]<<16)|displayParts[1];
inline constexpr unsigned displayLow=(displayParts[2]<<16)|displayParts[3];
}
#endif
#endif
