#include "psp_nativemaker/host_api.h"
#include <stddef.h>
int main(void){
    const nm_host_api_v1* api=nm_get_host_api(NM_HOST_ABI_V1,sizeof(nm_host_api_v1));
    if(!api||api->struct_size!=sizeof(nm_host_api_v1)||api->abi_version!=NM_HOST_ABI_V1)return 1;
    if(nm_get_host_api(0,sizeof(nm_host_api_v1))||nm_get_host_api(NM_HOST_ABI_V1,0))return 2;
    nm_host_state_v1 state={0};state.struct_size=sizeof(state);
    if(api->state(NULL,&state)!=NM_HOST_INVALID_ARGUMENT)return 3;
    api->destroy(NULL);return 0;
}
