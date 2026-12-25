#ifndef PODKOP_CLASH_API_H
#define PODKOP_CLASH_API_H

#include "config.h"

int clash_api_open_socket(const char *bind_ip, uint16_t port);
void clash_api_handle_client(int client_fd, app_config *cfg);

#endif /* PODKOP_CLASH_API_H */
