#include <stdint.h>
typedef struct {
    uint32_t input,weight,bias,output,witness,positions,tiny,inspect,slice;
} Call;
_Static_assert(sizeof(Call)==36,"TNPU and host must agree on the call layout");
