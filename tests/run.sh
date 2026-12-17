#!/bin/sh
# Build and run the host tests for the packet helpers in p1p2_pkt.h.
set -e
cd "$(dirname "$0")"
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -o test_p1p2 test_p1p2.cpp
./test_p1p2
