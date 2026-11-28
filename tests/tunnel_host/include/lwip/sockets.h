#pragma once
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#ifdef __APPLE__
#define TCP_KEEPIDLE TCP_KEEPALIVE
#endif
