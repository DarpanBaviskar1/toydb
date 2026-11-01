a.out : am.o amfns.o amsearch.o aminsert.o amstack.o amglobals.o ../pflayer/pflayer.o main.o amscan.o amprint.o
	cc am.o amfns.o amsearch.o aminsert.o  amstack.o amglobals.o ../pflayer/pflayer.o main.o amscan.o amprint.o 

amlayer.o : am.o amfns.o amsearch.o aminsert.o amstack.o amglobals.o amscan.o amprint.o
	ld -r am.o amfns.o amsearch.o aminsert.o  amstack.o amglobals.o amscan.o amprint.o  -o amlayer.o

am.o : am.c am.h pf.h
	cc -c am.c

amfns.o : amfns.c am.h pf.h
	cc -c amfns.c

amsearch.o : amsearch.c am.h pf.h
	cc -c amsearch.c

aminsert.o : aminsert.c am.h pf.h
	cc -c aminsert.c

amscan.o : amscan.c am.h pf.h
	cc -c amscan.c

amstack.o : amstack.c am.h pf.h
	cc -c amstack.c

amglobals.o : amglobals.c am.h
	cc -c amglobals.c

amprint.o : amprint.c am.h pf.h 
	cc -c amprint.c

analysis.o : analysis.c am.h pf.h ../slotted.h
	cc -c analysis.c

../slotted.o : ../slotted.c ../slotted.h ../pflayer/pf.h
	cc -c ../slotted.c -o ../slotted.o

analysis_runner : amlayer.o analysis.o ../pflayer/pflayer.o ../slotted.o
	cc -o analysis_runner amlayer.o analysis.o ../pflayer/pflayer.o ../slotted.o

analysis-run : analysis_runner
	./analysis_runner

benchmark.o : benchmark.c am.h pf.h ../pflayer/pftypes.h ../pflayer/wal.h
	cc -c benchmark.c

benchmark_runner : amlayer.o benchmark.o ../pflayer/pflayer.o
	cc -o benchmark_runner amlayer.o benchmark.o ../pflayer/pflayer.o

benchmark-run : benchmark_runner
	./benchmark_runner --quick

benchmark-full : benchmark_runner
	./benchmark_runner

.PHONY: analysis-run benchmark-run benchmark-full

main.o : main.c am.h pf.h 
	cc -c main.c
