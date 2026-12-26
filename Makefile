CC=gcc
# the library is C99; C++ compilers (the g++ CI job builds the C files as C++)
# keep their default standard
CSTD=-std=c99
CWARN=-Wstrict-prototypes
ifneq (,$(findstring ++,$(CC)))
CSTD=
CWARN=
endif
COMPFLAGS=$(CSTD) -lm -Wall -Wpedantic -Winline -Wextra -Wno-long-long -Wshadow $(CWARN)
# the library itself is also clean of implicit conversions
LIBWARN=-Wconversion
DISTDIR=dist
SRCDIR=src
TESTDIR=tests
EXAMPLEDIR=examples
UNKNOWN_PRAGMAS=-Wno-unknown-pragmas

all: countingbloom
	$(CC) -o ./$(DISTDIR)/cblm ./$(DISTDIR)/counting_bloom.o ./$(EXAMPLEDIR)/counting_bloom_test.c $(COMPFLAGS) $(CCFLAGS)
	$(CC) -o ./$(DISTDIR)/cblmix ./$(DISTDIR)/counting_bloom.o ./$(EXAMPLEDIR)/counting_bloom_test_import_export.c $(COMPFLAGS) $(CCFLAGS)
	$(CC) -o ./$(DISTDIR)/cblmd ./$(DISTDIR)/counting_bloom.o ./$(EXAMPLEDIR)/counting_bloom_on_disk.c $(COMPFLAGS) $(CCFLAGS) -lcrypto

debug: COMPFLAGS += -g
debug: all

release: COMPFLAGS += -O3
release: all

test: COMPFLAGS += --coverage
test: countingbloom
	$(CC) ./$(DISTDIR)/counting_bloom.o ./$(TESTDIR)/testsuite.c $(CCFLAGS) $(COMPFLAGS) $(UNKNOWN_PRAGMAS) -o ./$(DISTDIR)/test -g -lcrypto

# build the tests with AddressSanitizer + UndefinedBehaviorSanitizer; any
# sanitizer report makes the test binary exit non-zero (use `make runtests`)
sanitize: COMPFLAGS += -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined
sanitize: test

# Allocation-failure tests: the library is compiled with tests/alloc_override.h
# force-included, so its malloc/calloc/realloc calls can be made to fail on
# demand, then tests/alloc_counting_bloom_test.c sweeps its operations under
# ASan/UBSan (LeakSanitizer on Linux). The harness (tests/alloc_fail.*,
# tests/alloc_override.h) is shared with barrust/c-utils.
# alloc_override.h includes system headers before the library source can ask
# for POSIX, so ask on the command line
ALLOCFLAGS=-g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined -D_POSIX_C_SOURCE=200809L
test-alloc:
	$(CC) $(ALLOCFLAGS) $(filter-out -lm,$(COMPFLAGS)) $(LIBWARN) $(UNKNOWN_PRAGMAS) $(CCFLAGS) -include $(TESTDIR)/alloc_override.h -c $(SRCDIR)/counting_bloom.c -o $(DISTDIR)/alloc-counting_bloom.o
	$(CC) $(ALLOCFLAGS) $(DISTDIR)/alloc-counting_bloom.o $(TESTDIR)/alloc_fail.c $(TESTDIR)/alloc_counting_bloom_test.c $(COMPFLAGS) $(UNKNOWN_PRAGMAS) $(CCFLAGS) -lm -o $(DISTDIR)/alloc_test
	./$(DISTDIR)/alloc_test

# The public header must compile on its own (include what it uses)
check-headers:
	$(CC) $(filter-out -lm,$(COMPFLAGS)) $(CCFLAGS) -Wno-unused-function -fsyntax-only -x c $(SRCDIR)/counting_bloom.h
	@ echo "header compiles on its own"

# Build (with optimizations) and run the benchmarks in ./benchmarks
BENCHFLAGS=-O2
bench:
	$(CC) $(BENCHFLAGS) benchmarks/counting_bloom_bench.c $(SRCDIR)/counting_bloom.c $(COMPFLAGS) $(UNKNOWN_PRAGMAS) $(CCFLAGS) -o $(DISTDIR)/bench
	./$(DISTDIR)/bench

runtests:
	@ if [ -f "./$(DISTDIR)/test" ]; then ./$(DISTDIR)/test; fi

countingbloom:
	$(CC) -c ./$(SRCDIR)/counting_bloom.c -o ./$(DISTDIR)/counting_bloom.o $(filter-out -lm,$(COMPFLAGS)) $(LIBWARN) $(CCFLAGS)

clean:
	#library
	if [ -f "./$(DISTDIR)/counting_bloom.o" ]; then rm -r ./$(DISTDIR)/counting_bloom.o; fi
	# examples
	if [ -f "./$(DISTDIR)/cblm" ]; then rm -r ./$(DISTDIR)/cblm; fi
	if [ -f "./$(DISTDIR)/cblmix" ]; then rm -r ./$(DISTDIR)/cblmix; fi
	if [ -f "./$(DISTDIR)/cblmd" ]; then rm -r ./$(DISTDIR)/cblmd; fi
	if [ -f "./$(DISTDIR)/test.cbm" ]; then rm -r ./$(DISTDIR)/test.cbm; fi
	# remove testsuite and coverage items
	if [ -f "./$(DISTDIR)/test" ]; then rm -rf ./$(DISTDIR)/*.gcno; fi
	if [ -f "./$(DISTDIR)/test" ]; then rm -rf ./$(DISTDIR)/*.gcda; fi
	if [ -f "./$(DISTDIR)/test" ]; then rm -r ./$(DISTDIR)/test; fi
	rm -f ./$(DISTDIR)/alloc-counting_bloom.o ./$(DISTDIR)/alloc_test ./$(DISTDIR)/alloc_test_counting_bloom.cbm
	rm -f ./$(DISTDIR)/bench ./$(DISTDIR)/bench_counting_bloom.cbm ./$(DISTDIR)/bench_counting_bloom_export.cbm
	rm -f ./*.gcno
	rm -f ./*.gcda
	rm -f ./*.gcov
