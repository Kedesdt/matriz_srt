#pragma once
#include <gst/gst.h>

#ifdef _WIN32
#ifdef MATRIX_SRT_DLL_EXPORTS
#define MATRIX_SRT_DLL_API __declspec(dllexport)
#else
#define MATRIX_SRT_DLL_API __declspec(dllimport)
#endif
#else
#define MATRIX_SRT_DLL_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

	
	struct Input {
		int port;
		GstElement* source, *queue;
	};
	struct Output {
		int port;
		int input_linked_number;
		GstElement* sink, *tee, *queue;
		GstPad* tee_src_pad;
		GMutex link_mutex;
		gboolean relink_pending;
		guint active_link_request_id;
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
		guint request_id;
		gint ref_count;
		gint callback_completed;
		gint callback_success;
	};

	MATRIX_SRT_DLL_API Matrix* matrix_srt_init(int size, int inicial_port);
	MATRIX_SRT_DLL_API Matrix* create_matrix(int size, int inicial_port);

	MATRIX_SRT_DLL_API int matrix_gst_init(void);
	MATRIX_SRT_DLL_API Matrix* matrix_srt_init(int size, int inicial_port);
	MATRIX_SRT_DLL_API int set_matrix_playing(Matrix* matrix);
	MATRIX_SRT_DLL_API int close_matrix(Matrix* matrix);
	MATRIX_SRT_DLL_API Matrix* init_matrix(int size, int inicial_port);

	MATRIX_SRT_DLL_API int matrix_link(Matrix* m, int input, int output);
	int matrix_unlink(Output* output);
	void free_matrix(Matrix* m);
#ifdef MATRIX_BUILD_TEST
	int main(int argc, char** argv);
#endif
#ifdef __cplusplus
}
#endif