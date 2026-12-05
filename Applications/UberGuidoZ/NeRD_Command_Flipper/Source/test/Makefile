# Host build of the nerd-core self-test. Requires libmbedtls-dev.
CORE := ../core
CC ?= gcc
CFLAGS := -std=c11 -Wall -Wextra -O2 -I$(CORE)
LDLIBS := -lmbedtls -lmbedx509 -lmbedcrypto

CORE_SRCS := \
	$(CORE)/nerd_crypto.c \
	$(CORE)/nerd_hex.c \
	$(CORE)/nerd_frame.c \
	$(CORE)/nerd_tlv8.c \
	$(CORE)/nerd_opack.c \
	$(CORE)/nerd_srp.c \
	$(CORE)/nerd_session.c

test_vectors: test_vectors.c $(CORE_SRCS)
	$(CC) $(CFLAGS) $< $(CORE_SRCS) -o $@ $(LDLIBS)

test_session: test_session.c $(CORE_SRCS)
	$(CC) $(CFLAGS) $< $(CORE_SRCS) -o $@ $(LDLIBS)

.PHONY: run clean
run: test_vectors test_session
	./test_vectors
	@echo
	./test_session

clean:
	rm -f test_vectors test_session
