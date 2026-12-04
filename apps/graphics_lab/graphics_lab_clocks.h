#ifndef GRAPHICS_LAB_CLOCKS_H
#define GRAPHICS_LAB_CLOCKS_H

/* Execute on an idle rendering path after all device work has been drained.
 * argv[0] is the 'clock' token. An omitted profile only reads the clocks. */
int graphics_lab_clock_command(int argc,char **argv);

#endif
