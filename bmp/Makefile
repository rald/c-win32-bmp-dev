CC = gcc
WINDRES = windres
CFLAGS = -s -Os -std=c99 -mwindows -I.
LIBS = -L. -lminiaudio -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lmsimg32 -lm

bmp.exe: bmp.c bmp_res.o
	$(CC) $(CFLAGS) bmp.c bmp_res.o -o bmp.exe $(LIBS)

bmp_res.o: bmp.rc icon.ico
	$(WINDRES) bmp.rc -O coff -o bmp_res.o

clean:
	rm -f bmp.exe bmp_res.o
