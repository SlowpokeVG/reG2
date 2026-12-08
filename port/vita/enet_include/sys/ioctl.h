// The Vita's newlib has no sys/ioctl.h, which ENet's unix.c includes: built with HAS_FCNTL, it never calls ioctl.
#pragma once
