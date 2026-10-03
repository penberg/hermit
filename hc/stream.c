#include "hc.h"

#include <stdlib.h>
#include <string.h>

struct stream *stream__open(const char *filename)
{
	FILE *input = fopen(filename, "r");
	if (!input) {
		return NULL;
	}

	struct stream *stream = malloc(sizeof(*stream));
	if (!stream) {
		fclose(input);
		return NULL;
	}

	stream->path = strdup(filename);
	stream->input = input;
	stream->line = 1;
	stream->column = 1;
	return stream;
}

int stream__getc(struct stream *stream)
{
	int ch = fgetc(stream->input);
	if (ch == '\n') {
		stream->line++;
		stream->column = 1;
	} else {
		stream->column++;
	}
	return ch;
}

void stream__ungetc(struct stream *stream, int ch)
{
	if (ch == '\n') {
		stream->line--;
	}
	stream->column--;
	ungetc(ch, stream->input);
}

void stream__close(struct stream *stream)
{
	fclose(stream->input);
	free(stream->path);
	free(stream);
}
