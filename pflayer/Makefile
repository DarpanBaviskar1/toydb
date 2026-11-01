#PUBLICDIR= /usr0/cs564/public/project
SRC= buf.c hash.c pf.c wal.c
OBJ= buf.o hash.o pf.o wal.o
HDR = pftypes.h pf.h wal.h

pflayer.o: $(OBJ)
	ld -r -o pflayer.o $(OBJ)

tests: testhash testpf

testpf: testpf.o pflayer.o
	cc -o testpf testpf.o pflayer.o

testhash: testhash.o pflayer.o
	cc -o testhash testhash.o pflayer.o

$(OBJ): $(HDR)

testhash.o: $(HDR)

testpf.o: $(HDR)

lint: 
	lint $(SRC)

install: pflayer.o 

