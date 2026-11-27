#include "shm_ipc_client.h"
#include <stdlib.h>

shm_ipc_status shm_ipc_client_init(shm_ipc_client* client,
    const shm_ipc_transport* transport, shm_ipc_client_error_fn on_error,
    void* error_context)
{
    if (client == NULL || transport == NULL || transport->exchange == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    client->transport = *transport;
    client->on_error = on_error;
    client->error_context = error_context;
    return SHM_IPC_OK;
}

void shm_ipc_client_report_error(const shm_ipc_client* client,
    uint16_t function_id, shm_ipc_status status)
{
    if (client != NULL && client->on_error != NULL)
    {
        client->on_error(client->error_context, function_id, status);
        return;
    }
    abort();
}
