#include "shm_ipc_freertos.h"
#include "erpc_rpmsg_lite_base_transport.h"
extern "C" struct rpmsg_lite_instance* shm_ipc_erpc_link(void* transport)
{
    if (!transport) return NULL;
    return reinterpret_cast<erpc::RPMsgBaseTransport*>(transport)->get_rpmsg_lite_instance();
}
