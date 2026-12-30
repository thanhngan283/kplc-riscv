CFLAGS = -c -Wall
CC = gcc

OBJS = main.o parser.o scanner.o reader.o charcode.o token.o error.o symtab.o semantics.o debug.o codegen.o

all: kplc kplrun

kplc: ${OBJS}
	${CC} ${OBJS} -o kplc

# The virtual machine lives in interpreter/ (it has its own instructions.c)
VM_SRCS = interpreter/main.c interpreter/VM_duongnn.c interpreter/instructions.c

kplrun: ${VM_SRCS} interpreter/vm_duongnn.h interpreter/instructions.h
	${CC} -Wall ${VM_SRCS} -o kplrun

.PHONY: all test clean

%.o: %.c
	${CC} ${CFLAGS} $<

JAVA ?= java
RARS ?= rars1_6.jar

test: kplc
	@for f in tests/*.kpl; do \
	  name=`basename $$f .kpl`; exp=tests/expected_output/$$name.txt; in=tests/input/$$name.txt; \
	  [ -f $$exp ] || { echo "$$name: SKIP"; continue; }; \
	  [ -f $$in ] || in=/dev/null; \
	  rm -f tests/$$name.s tests/$$name.out; \
	  ./kplc $$f tests/$$name.s > /dev/null; \
	  timeout 60 $(JAVA) -jar $(RARS) nc me tests/$$name.s < $$in > tests/$$name.out 2> /dev/null; \
	  if cmp -s tests/$$name.out $$exp; then echo "$$name: OK"; \
	  else echo "$$name: DIFFERENT"; fi; \
	done

clean:
	rm -f *.o *~ kplc kplrun kplc.exe kplrun.exe tests/*.out tests/*.s
