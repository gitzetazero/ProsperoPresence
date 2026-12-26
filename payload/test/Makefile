# The payload's encrypted connection, built for this PC (not the PS5) so the
# app's tests can talk to it: make -C payload/test
BEARSSL := ../third_party/bearssl
SRCS    := link_server.c ../link.c $(sort $(wildcard $(BEARSSL)/src/*/*.c))
OBJS    := $(patsubst %.c,build/%.o,$(subst ../,,$(SRCS)))

build/link_server: $(OBJS)
	$(CC) -fsanitize=address,undefined -o $@ $^

build/link_server.o: link_server.c ../link.h
	@mkdir -p $(@D)
	$(CC) -Wall -Wextra -Werror -g -fsanitize=address,undefined -D_GNU_SOURCE -c -o $@ $<

build/link.o: ../link.c ../link.h
	@mkdir -p $(@D)
	$(CC) -Wall -Wextra -Werror -g -fsanitize=address,undefined -D_GNU_SOURCE -I$(BEARSSL)/inc -c -o $@ $<

build/third_party/bearssl/%.o: $(BEARSSL)/%.c
	@mkdir -p $(@D)
	@$(CC) -w -O2 -I$(BEARSSL)/inc -I$(BEARSSL)/src -c -o $@ $<

clean:
	rm -rf build
