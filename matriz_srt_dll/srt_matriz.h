#pragma once
#include <gst/gst.h>
#ifdef __cplusplus
extern "C" {
#endif

	/*struct Link {
		int input;
		int output;
		GstElement* tee;
		GstPad* sink_pad;
		GstPad* tee_src_pad;
	};

	struct Links {
		Link* link_array;
		int size;
	};*/

	
	struct Input {
		int port;
		GstElement* source, *queue;
	};
	struct Output {
		int port;
		int input_linked_number;
		GstElement* sink, *tee, *queue;
		GstPad* tee_src_pad;
	};

	struct Matrix {
		int size;
		Input* inputs;
		Output* outputs;
		GstElement* pipeline;
		GstElement** tees;
	};

	struct RelinkContext {
		Matrix* matrix;
		int input;
		int output;
	};

	Matrix* matrix_srt_init(int size, int inicial_port);
	Matrix* create_matrix(int size, int inicial_port);

	int matrix_link(Matrix* m, int input, int output);
	int matrix_unlink(Output* output);
	void free_matrix(Matrix* m);
	int main(int argc, char** argv);

#ifdef __cplusplus
}
#endif