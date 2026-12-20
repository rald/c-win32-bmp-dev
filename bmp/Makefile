CC = gcc
CFLAGS = -s -Os -std=c99 -mwindows -I.
LIBS = -L. -lminiaudio -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lmsimg32 -lm

bmp.exe: bmp.c
	$(CC) $(CFLAGS) bmp.c -o bmp.exe $(LIBS)

clean:
	rm -f bmp.exe
