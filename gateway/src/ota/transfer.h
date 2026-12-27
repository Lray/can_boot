#ifndef TRANSFER_H
#define TRANSFER_H

#include <stdint.h>

#include "uds_client.h"

#define TRANSFER_ERR_INVALID_ARG (-401)
#define TRANSFER_ERR_SYSTEM (-402)
#define TRANSFER_ERR_BLOCK_PAYLOAD (-403)

/* Transfer image_size bytes from the caller's memfd, starting at offset zero. */
int transfer_execute(UdsClient *client, int image_fd, uint32_t image_size);

#endif /* TRANSFER_H */
