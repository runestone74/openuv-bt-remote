CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -Iprotocol

.PHONY: test flipper openuv clean

test: build/test_host
	./build/test_host

build/test_host: tests/test_host.c protocol/remote_proto.c protocol/gray.c protocol/remote_proto.h protocol/gray.h
	mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_host.c protocol/remote_proto.c protocol/gray.c

flipper:
	$(MAKE) -C flipper/openuv_remote -f $(HOME)/.ufbt/current/scripts/ufbt/SConstruct 2>/dev/null || ufbt -C flipper/openuv_remote

openuv:
	node tools/build_bt_remote.mjs

clean:
	rm -rf build flipper/openuv_remote/dist flipper/openuv_remote/.ufbt
