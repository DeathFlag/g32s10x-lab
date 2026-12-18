#ifndef USB_DISPLAY_UAC_COMPAT_H
#define USB_DISPLAY_UAC_COMPAT_H

/* SDK renamed the UAC gadget header and two identifiers; UAC1 protocol and
 * the rest of the interface are unchanged. This header only selects names.
 * Include USB_DISPLAY_UAC_HEADER at the point the SDK header is needed so
 * lightweight declarations do not force the USB gadget header dependency. */
#if defined(__has_include)
#if __has_include("usb/gadget_display_uac_hid.h")
#define USB_DISPLAY_UAC_HEADER "usb/gadget_display_uac_hid.h"
#define USB_DISPLAY_UAC_PARAMS struct uac_params
#define USB_DISPLAY_UAC_PLAYBACK_READ gadget_uac_playback_read
#else
#define USB_DISPLAY_UAC_HEADER "usb/gadget_display_uac1_hid.h"
#define USB_DISPLAY_UAC_PARAMS struct uac1_params
#define USB_DISPLAY_UAC_PLAYBACK_READ gadget_uac1_playback_read
#endif
#else
#define USB_DISPLAY_UAC_HEADER "usb/gadget_display_uac1_hid.h"
#define USB_DISPLAY_UAC_PARAMS struct uac1_params
#define USB_DISPLAY_UAC_PLAYBACK_READ gadget_uac1_playback_read
#endif

#endif
