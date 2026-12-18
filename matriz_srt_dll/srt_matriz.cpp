#include "srt_matriz.h"
#include <gst/gst.h>
#include <malloc.h>
#include <new>

static volatile gint next_link_request_id = 0;

class GMutexGuard {
public:
	explicit GMutexGuard(GMutex* mutex) : mutex_(mutex) {
		g_mutex_lock(mutex_);
	}

	~GMutexGuard() {
		if (mutex_ != NULL) {
			g_mutex_unlock(mutex_);
		}
	}

	void unlock() {
		if (mutex_ != NULL) {
			g_mutex_unlock(mutex_);
			mutex_ = NULL;
		}
	}

private:
	GMutex* mutex_;
};

static void relink_context_unref(RelinkContext* context) {
	if (context != NULL && g_atomic_int_dec_and_test(&context->ref_count)) {
		delete context;
	}
}

class RelinkContextCleanup {
public:
	RelinkContextCleanup(RelinkContext* context, Output* output)
		: context_(context), output_(output) {}

	~RelinkContextCleanup() {
		if (output_->active_link_request_id == context_->request_id) {
			output_->relink_pending = FALSE;
			output_->active_link_request_id = 0;
			g_print(
				"matrix_link[%u]: relink finalizado; saida %d liberada.\n",
				context_->request_id,
				context_->output);
		}
		g_atomic_int_set(&context_->callback_completed, TRUE);
		relink_context_unref(context_);
	}

private:
	RelinkContext* context_;
	Output* output_;
};

Matrix matrix;

Matrix* init_matrix(int size, int inicial_port) {
	matrix_gst_init();
	Matrix* matrix =  matrix_srt_init(size, inicial_port);
	set_matrix_playing(matrix);
	return matrix;
}

int matrix_gst_init(void) {
	static bool initialized = false;
	if (!initialized) {
		initialized = true;
		gst_init(NULL, NULL);
	}
	return 0;
}


int close_matrix(Matrix* matrix) {
	if (!matrix) {
		return -1;
	}
	free_matrix(matrix);
	return 0;
}

int set_matrix_playing(Matrix* matrix) {
	if (!matrix) {
		return -1;
	}
	GstStateChangeReturn ret = gst_element_set_state(matrix->pipeline, GST_STATE_PLAYING);
	if (ret == GST_STATE_CHANGE_FAILURE) {
		g_printerr("Não foi possível mudar para o estado PLAYING.\n");
		free_matrix(matrix);
		return -1;
	}
	else if (ret == GST_STATE_CHANGE_NO_PREROLL) {
		g_print("Pipeline está em estado PLAYING, mas não há preroll.\n");
	}

	else if (ret == GST_STATE_CHANGE_SUCCESS) {
		g_print("Pipeline mudou para o estado PLAYING com sucesso.\n");
	}
	else if (ret == GST_STATE_CHANGE_ASYNC) {
		g_print("Pipeline está mudando para o estado PLAYING de forma assíncrona.\n");
		// Aguarde até que a mudança de estado seja concluída
		GstBus* bus = gst_element_get_bus(matrix->pipeline);
		GstMessage* msg = gst_bus_timed_pop_filtered(
			bus,
			GST_CLOCK_TIME_NONE,
			static_cast<GstMessageType>(GST_MESSAGE_ASYNC_DONE | GST_MESSAGE_ERROR));

		if (msg != NULL) {
			if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
				GError* err;
				gchar* debug_info;

				gst_message_parse_error(msg, &err, &debug_info);
				g_printerr("Erro recebido do elemento %s: %s\n", GST_OBJECT_NAME(msg->src), err->message);
				g_printerr("Informação de depuração: %s\n", debug_info ? debug_info : "nenhuma");
				g_clear_error(&err);
				g_free(debug_info);

				gst_message_unref(msg);
				gst_object_unref(bus);

				g_printerr("main: erro ao mudar a pipeline para PLAYING.\n");
				return -1;
			}

			else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ASYNC_DONE) {
				g_print("Mudança de estado para PLAYING concluída.\n");
			}
			gst_message_unref(msg);
		}
		gst_object_unref(bus);
	}
	return 0;
}

int init_input(Matrix *m, int index, int port) {
	if (!m || index < 0 || index >= m->size) {
		return -1;
	}

	m->inputs[index].port = port;
	gchar* source_name = g_strdup_printf("input_%d", index);
	m->inputs[index].source = gst_element_factory_make("srtserversrc", source_name);
	
	m->inputs[index].queue = gst_element_factory_make("queue", g_strdup_printf("input_queue_%d", index));
	g_free(source_name);

	if (!m->inputs[index].source) {
		g_printerr("Não foi possível criar o elemento srtserversrc para a entrada %d.\n", index);
		return -1;
	}
	if (!m->inputs[index].queue) {
		g_printerr("Não foi possível criar o elemento queue para a entrada %d.\n", index);
		return -1;
	}
	g_object_set(G_OBJECT(m->inputs[index].source), "uri", g_strdup_printf("srt://0.0.0.0:%d?mode=listener", m->inputs[index].port), NULL);
	g_object_set(G_OBJECT(m->inputs[index].source), "wait-for-connection", FALSE, NULL); // Não bloque a execução esperando por uma conexão
	g_object_set(G_OBJECT(m->inputs[index].source), "keep-listening", TRUE, NULL); // aguarda novas conexões após a primeira conexão ser encerrada
	g_object_set(G_OBJECT(m->inputs[index].queue), "max-size-buffers", 10, NULL);

	return 0;
}

int init_output(Matrix *m, int index, int port) {
	if (!m || index < 0 || index >= m->size) {
		return -1;
	}
	m->outputs[index].port = port;
	m->outputs[index].input_linked_number = -1; // Inicializa como não vinculado
	gchar* sink_name = g_strdup_printf("output_%d", index);
	m->outputs[index].sink = gst_element_factory_make("srtserversink", sink_name);
	sink_name = g_strdup_printf("output_queue_%d", index);
	m->outputs[index].queue = gst_element_factory_make("queue", sink_name);
	g_free(sink_name);
	if (!m->outputs[index].sink) {
		g_printerr("Não foi possível criar o elemento srtserversink para a saída %d.\n", index);
		return -1;
	}
	g_object_set(G_OBJECT(m->outputs[index].sink), "uri", g_strdup_printf("srt://0.0.0.0:%d?mode=listener", m->outputs[index].port), NULL);
	g_object_set(G_OBJECT(m->outputs[index].queue), "max-size-buffers", 10, NULL);

	return 0;
}

int add_fake_sink(GstElement* tee, int index) {
	
	gchar* sink_name = g_strdup_printf("fake_sink_%d", index);
	GstElement* fake_sink = gst_element_factory_make("fakesink", sink_name);
	g_free(sink_name);
	if (!fake_sink) {
		g_printerr("Não foi possível criar o elemento fakesink.\n");
		return -1;
	}

	GstPad* sink_pad = gst_element_get_static_pad(fake_sink, "sink");
	GstPad* tee_src_pad = gst_element_request_pad_simple(tee, "src_%u");


	if (tee_src_pad == NULL || sink_pad == NULL) {
		g_printerr(
			"Não foi possível obter os pads do tee ou do sink.\n");

		if (tee_src_pad != NULL) {
			gst_element_release_request_pad(tee, tee_src_pad);
			gst_object_unref(tee_src_pad);
		}

		if (sink_pad != NULL) {
			gst_object_unref(sink_pad);
		}

		GstPadLinkReturn pad_link_result = gst_pad_link(tee_src_pad, sink_pad);
		gst_object_unref(sink_pad);

		if (pad_link_result != GST_PAD_LINK_OK) {
			g_printerr(
				"Não foi possível linkar o pad do tee com o pad do fakesink.\n");
			gst_element_release_request_pad(tee, tee_src_pad);
			gst_object_unref(tee_src_pad);
			gst_object_unref(fake_sink);
			return -1;
		}
	}
	return 0;
}
int init_tee(Matrix *m, int index) {
	if (!m || index < 0 || index >= m->size) {
		return -1;
	}
	gchar* tee_name = g_strdup_printf("tee_%d", index);
	m->tees[index] = gst_element_factory_make("tee", tee_name);
	g_free(tee_name);
	if (!m->tees[index]) {
		g_printerr("Não foi possível criar o elemento tee para a entrada %d.\n", index);
		return -1;
	}
	g_object_set(G_OBJECT(m->tees[index]), "allow-not-linked", TRUE, NULL);
	//add_fake_sink(m->tees[index], index);
	return 0;
}

Matrix* matrix_srt_init(int size, int inicial_port) {
	
	Matrix* m = create_matrix(size, inicial_port);
	if (!m) {
		return NULL; // Erro ao criar a matriz
	}
	for (int i = 0; i < size; i++) {

		if (init_input(m, i, inicial_port + i) != 0) {
			g_printerr("Não foi possível inicializar a entrada %d.\n", i);
			free_matrix(m);
			return NULL;
		}
		g_print("Input %d: Port %d, Source: %s\n", i, m->inputs[i].port, g_strdup_printf("srt://0.0.0.0:%d?mode=listener", m->inputs[i].port));
		
		if (init_output(m, i, inicial_port + size + i) != 0) {
			g_printerr("Não foi possível inicializar a saída %d.\n", i);
			free_matrix(m);
			return NULL;
		}
		g_print("Output %d: Port %d, Sink: %s\n", i, m->outputs[i].port, g_strdup_printf("srt://0.0.0.0:%d?mode=listener", m->outputs[i].port));
		if (init_tee(m, i) != 0) {
			g_printerr("Não foi possível inicializar o tee %d.\n", i);
			free_matrix(m);
			return NULL;
		}
		g_print("Tee %d: Created successfully.\n", i);
		if (!m->inputs[i].source || 
			!m->outputs[i].sink  || 
			!m->tees[i]          || 
			!m->inputs[i].queue  ||
			!m->outputs[i].queue) {
			g_printerr("Não foi possível criar os elementos para a entrada %d e saída %d.\n", i, i);
			free_matrix(m);
			return NULL;
		}

		gst_bin_add_many(GST_BIN(m->pipeline), m->inputs[i].source, m->inputs[i].queue, m->tees[i], m->outputs[i].queue, m->outputs[i].sink, NULL);
		g_print("Elements added to pipeline for input %d.\n", i);
		
		if (!gst_element_link_many(m->inputs[i].source, m->inputs[i].queue, m->tees[i], NULL)) {
			g_printerr("Não foi possível linkar os elementos para a entrada %d, queue %d e tee %d.\n", i, i, i);
			free_matrix(m);
			return NULL;
		}
		if (!gst_element_link_many(m->outputs[i].queue, m->outputs[i].sink, NULL)) {
			g_printerr("Não foi possível linkar os elementos para a saída %d.\n", i);
			free_matrix(m);
			return NULL;
		}

		g_print("Linking output %d to input %d.\n", i, i);
		matrix_link(m, i, i);
		g_print("Input %d linked to Output %d.\n", i, i);
		
		g_print("Input %d: Port %d, Source: %s\n", i, m->inputs[i].port, g_strdup_printf("srt://0.0.0.0:%d?mode=listener", m->inputs[i].port));
		g_print("Output %d: Port %d, Sink: %s\n", i, m->outputs[i].port, g_strdup_printf("srt://0.0.0.0:%d?mode=listener", m->outputs[i].port));
	}

	return m;

};

Matrix* create_matrix(int size, int inicial_port) {
	
	Matrix *m = (Matrix*)malloc(sizeof(Matrix));
	if (m) {

		m->size = size;
		m->inputs = (Input*)malloc(size * sizeof(Input));
		m->outputs = (Output*)malloc(size * sizeof(Output));
		m->tees = (GstElement**)malloc(size * sizeof(GstElement*));
		m->pipeline = gst_pipeline_new("matrix-pipeline");

		if (!m->inputs  || 
			!m->outputs || 
			!m->tees) {

			free(m->inputs);
			free(m->outputs);
			free(m->tees);

			if (m->pipeline != NULL) {
				gst_object_unref(m->pipeline);
			}
			free(m);
			
			g_printerr("Erro ao alocar memória para a matriz.\n");
			return NULL;
		}
		for (int i = 0; i < size; i++) {

			m->inputs[i].port = inicial_port + i;
			m->inputs[i].source = NULL; // Inicializa como NULL
			m->inputs[i].queue = NULL; // Inicializa como NULL

			m->outputs[i].port = inicial_port + size + i;
			m->outputs[i].input_linked_number = -1; // Inicializa como não vinculado
			m->outputs[i].sink = NULL; // Inicializa como NULL
			m->outputs[i].tee_src_pad = NULL; // Inicializa como NULL
			m->outputs[i].queue = NULL; // Inicializa como NULL
			m->outputs[i].tee = NULL; // Inicializa como NULL
			g_mutex_init(&m->outputs[i].link_mutex);
			m->outputs[i].relink_pending = FALSE;
			m->outputs[i].active_link_request_id = 0;


		}
		g_print("Matriz inicializada com sucesso.\n");
		return m;
	}
	g_print("Erro ao alocar memória para a matriz.\n");
	return NULL;
}

static GstPadProbeReturn relink_probe_callback(
	GstPad* blocked_pad,
	GstPadProbeInfo* info,
	gpointer user_data)
{
	(void)info;
	RelinkContext* context =
		static_cast<RelinkContext*>(user_data);
	if (context == NULL) {
		g_printerr("relink: contexto nulo recebido pelo callback.\n");
		return GST_PAD_PROBE_REMOVE;
	}
	if (context->matrix == NULL ||
		context->output < 0 || context->output >= context->matrix->size) {
		g_printerr("relink: contexto invalido recebido pelo callback.\n");
		g_atomic_int_set(&context->callback_completed, TRUE);
		relink_context_unref(context);
		return GST_PAD_PROBE_REMOVE;
	}

	Matrix* matrix = context->matrix;
	Output* output = &matrix->outputs[context->output];
	GMutexGuard lock(&output->link_mutex);
	RelinkContextCleanup cleanup(context, output);

	g_print(
		"matrix_link[%u]: callback iniciado; entrada=%d saida=%d pad=%p.\n",
		context->request_id,
		context->input,
		context->output,
		(void*)blocked_pad);
	if (!output->relink_pending ||
		output->active_link_request_id != context->request_id ||
		output->tee_src_pad != blocked_pad) {
		g_printerr(
			"matrix_link[%u]: callback obsoleto; estado nao corresponde ao pedido.\n",
			context->request_id);
		return GST_PAD_PROBE_REMOVE;
	}

	GstElement* old_tee = output->tee;
	GstPad* old_tee_src_pad = output->tee_src_pad;
	if (old_tee == NULL || old_tee_src_pad == NULL || output->queue == NULL) {
		g_printerr(
			"matrix_link[%u]: estado antigo incompleto (tee=%p, pad=%p, queue=%p).\n",
			context->request_id,
			(void*)old_tee,
			(void*)old_tee_src_pad,
			(void*)output->queue);
		return GST_PAD_PROBE_REMOVE;
	}

	GstPad* old_sink_pad =
		gst_element_get_static_pad(
			output->queue,
			"sink");

	if (old_sink_pad == NULL) {
		g_printerr(
			"relink: não foi possível obter o pad antigo do sink.\n");
		return GST_PAD_PROBE_REMOVE;
	}

	g_print("matrix_link[%u]: desligando ligacao antiga.\n", context->request_id);
	gboolean unlinked = gst_pad_unlink(
		old_tee_src_pad,
		old_sink_pad);

	gst_object_unref(old_sink_pad);

	if (!unlinked) {
		g_printerr(
			"relink: não foi possível desligar o pad antigo.\n");
		return GST_PAD_PROBE_REMOVE;
	}

	gst_element_release_request_pad(
		old_tee,
		old_tee_src_pad);

	gst_object_unref(old_tee_src_pad);

	output->tee = NULL;
	output->tee_src_pad = NULL;
	output->input_linked_number = -1;
	g_print("matrix_link[%u]: ligacao antiga removida.\n", context->request_id);

	GstElement* new_tee =
		matrix->tees[context->input];
	if (new_tee == NULL) {
		g_printerr(
			"matrix_link[%u]: tee da entrada %d esta nulo.\n",
			context->request_id,
			context->input);
		return GST_PAD_PROBE_REMOVE;
	}

	g_print("matrix_link[%u]: solicitando novos pads.\n", context->request_id);
	GstPad* new_tee_src_pad =
		gst_element_request_pad_simple(
			new_tee,
			"src_%u");

	GstPad* new_sink_pad =
		gst_element_get_static_pad(
			output->queue,
			"sink");

	if (new_tee_src_pad == NULL ||
		new_sink_pad == NULL) {
		g_printerr(
			"relink: não foi possível obter os novos pads.\n");

		if (new_tee_src_pad != NULL) {
			gst_element_release_request_pad(
				new_tee,
				new_tee_src_pad);

			gst_object_unref(new_tee_src_pad);
		}

		if (new_sink_pad != NULL) {
			gst_object_unref(new_sink_pad);
		}
		return GST_PAD_PROBE_REMOVE;
	}

	g_print("matrix_link[%u]: conectando novos pads.\n", context->request_id);
	GstPadLinkReturn link_result =
		gst_pad_link(
			new_tee_src_pad,
			new_sink_pad);

	gst_object_unref(new_sink_pad);

	if (link_result != GST_PAD_LINK_OK) {
		g_printerr(
			"relink: não foi possível criar a nova ligação: %s\n",
			gst_pad_link_get_name(link_result));

		gst_element_release_request_pad(
			new_tee,
			new_tee_src_pad);

		gst_object_unref(new_tee_src_pad);

		return GST_PAD_PROBE_REMOVE;
	}

	output->tee = new_tee;
	output->tee_src_pad = new_tee_src_pad;
	output->input_linked_number = context->input;

	g_print(
		"Saída %d agora está ligada à entrada %d.\n",
		context->output,
		context->input);
	g_atomic_int_set(&context->callback_success, TRUE);

	return GST_PAD_PROBE_REMOVE;
}

static int link_output_now(
	Matrix* matrix,
	int input,
	int output,
	guint request_id)
{
	Output* output_data =
		&matrix->outputs[output];

	GstElement* tee =
		matrix->tees[input];
	g_print(
		"matrix_link[%u]: ligacao inicial entrada=%d saida=%d; solicitando pad.\n",
		request_id,
		input,
		output);
	if (tee == NULL) {
		g_printerr("matrix_link[%u]: tee da entrada %d esta nulo.\n", request_id, input);
		return -1;
	}

	GstPad* tee_src_pad =
		gst_element_request_pad_simple(
			tee,
			"src_%u");

	if (tee_src_pad == NULL) {
		g_printerr(
			"link_output_now: não foi possível obter "
			"um request pad do tee %d.\n",
			input);

		return -1;
	}

	GstPad* sink_pad =
		gst_element_get_static_pad(
			output_data->queue,
			"sink");

	if (sink_pad == NULL) {
		g_printerr(
			"link_output_now: não foi possível obter "
			"o pad da queue %d.\n",
			output_data->queue);

		gst_element_release_request_pad(
			tee,
			tee_src_pad);

		gst_object_unref(tee_src_pad);

		return -1;
	}

	g_print("matrix_link[%u]: ligando request pad ao sink pad.\n", request_id);
	GstPadLinkReturn link_result =
		gst_pad_link(
			tee_src_pad,
			sink_pad);

	gst_object_unref(sink_pad);

	if (link_result != GST_PAD_LINK_OK) {
		g_printerr(
			"link_output_now: falha ao ligar "
			"entrada %d a saida %d: %s\n",
			input,
			output,
			gst_pad_link_get_name(link_result));

		gst_element_release_request_pad(
			tee,
			tee_src_pad);

		gst_object_unref(tee_src_pad);

		return -1;
	}

	output_data->tee = tee;
	output_data->tee_src_pad = tee_src_pad;
	output_data->input_linked_number = input;

	g_print(
		"matrix_link[%u]: ligacao inicial concluida; saida %d ligada a entrada %d.\n",
		request_id,
		output,
		input);

	return 0;
}

int matrix_link(
	Matrix* matrix,
	int input,
	int output)
{

	
	if (matrix == NULL) {
		g_printerr(
			"matrix_link: matriz nao inicializada.\n");

		return -1;
	}

	guint request_id = static_cast<guint>(g_atomic_int_add(&next_link_request_id, 1) + 1);
	g_print(
		"matrix_link[%u]: chamada recebida; matrix=%p input=%d output=%d thread=%p.\n",
		request_id,
		(void*)matrix,
		input,
		output,
		(void*)g_thread_self());

	if (input < 0 ||
		input >= matrix->size ||
		output < 0 ||
		output >= matrix->size) {
		g_printerr(
			"matrix_link: indices invalidos. "
			"input=%d, output=%d, size=%d\n",
			input,
			output,
			matrix->size);

		return -1;
	}

	Output* output_data =
		&matrix->outputs[output];
	GMutexGuard lock(&output_data->link_mutex);

	if (output_data->relink_pending) {
		g_printerr(
			"matrix_link[%u]: output %d ocupado com request [%u]; chamada recusada.\n",
			request_id,
			output,
			output_data->active_link_request_id);
		return -1;
	}

	if (output_data->tee_src_pad == NULL) {
		g_print("matrix_link[%u]: iniciando link inicial.\n", request_id);
		int result = link_output_now(matrix, input, output, request_id);
		g_print("matrix_link[%u]: link inicial retornou %d.\n", request_id, result);
		return result;
	}

	// A partir daqui, a saída já possui uma ligação.
	// Instale o pad probe para fazer a troca segura.
	RelinkContext* context = new (std::nothrow) RelinkContext;
	if (context == NULL) {
		g_printerr("matrix_link[%u]: falha ao alocar contexto do probe.\n", request_id);
		return -1;
	}

	context->matrix = matrix;
	context->input = input;
	context->output = output;
	context->request_id = request_id;
	context->ref_count = 2;
	context->callback_completed = FALSE;
	context->callback_success = FALSE;
	output_data->relink_pending = TRUE;
	output_data->active_link_request_id = request_id;
	GstPad* pad_to_probe = output_data->tee_src_pad;
	gst_object_ref(pad_to_probe);
	g_print(
		"matrix_link[%u]: probe IDLE solicitado; pad=%p.\n",
		request_id,
		(void*)pad_to_probe);
	lock.unlock();

	gulong probe_id =
		gst_pad_add_probe(
			pad_to_probe,
			GST_PAD_PROBE_TYPE_IDLE,
			relink_probe_callback,
			context,
			NULL);
	gst_object_unref(pad_to_probe);

	if (probe_id == 0) {
		gboolean callback_completed =
			g_atomic_int_get(&context->callback_completed);
		if (!callback_completed) {
			{
				GMutexGuard failure_lock(&output_data->link_mutex);
				if (output_data->active_link_request_id == request_id) {
					output_data->relink_pending = FALSE;
					output_data->active_link_request_id = 0;
				}
			}
			g_printerr(
				"matrix_link[%u]: probe não criado e callback não executado.\n",
				request_id);
			relink_context_unref(context);
			relink_context_unref(context);
			return -1;
		}

		gboolean callback_success =
			g_atomic_int_get(&context->callback_success);
		g_print(
			"matrix_link[%u]: probe IDLE executado imediatamente; resultado=%s.\n",
			request_id,
			callback_success ? "sucesso" : "falha");
		relink_context_unref(context);
		return callback_success ? 0 : -1;
	}

	g_print(
		"matrix_link[%u]: probe aceito (id=%lu); aguardando callback.\n",
		request_id,
		static_cast<unsigned long>(probe_id));
	relink_context_unref(context);
	return 0;
}
int matrix_unlink(Output* output) {
	if (output == NULL) {
		g_printerr("matrix_unlink: output nao inicializado.\n");
		return -1;
	}

	GMutexGuard lock(&output->link_mutex);
	if (output->relink_pending) {
		g_printerr(
			"matrix_unlink: operacao recusada; relink [%u] ainda pendente.\n",
			output->active_link_request_id);
		return -1;
	}
	if (output->tee == NULL || output->tee_src_pad == NULL || output->queue == NULL) {
		g_printerr(
			"matrix_unlink: estado incompleto. tee=%p, tee_src_pad=%p, queue=%p\n",
			(void*)output->tee,
			(void*)output->tee_src_pad,
			(void*)output->queue);
		return -1;
	}

	GstPad* sink_pad = gst_element_get_static_pad(output->queue, "sink");
	if (sink_pad == NULL) {
		g_printerr("matrix_unlink: nao foi possivel obter o sink pad da queue.\n");
		return -1;
	}
	gboolean unlinked = gst_pad_unlink(output->tee_src_pad, sink_pad);
	gst_object_unref(sink_pad);
	if (!unlinked) {
		g_printerr("matrix_unlink: nao foi possivel desligar os pads.\n");
		return -1;
	}

	output->input_linked_number = -1;
	gst_element_release_request_pad(output->tee, output->tee_src_pad);
	gst_object_unref(output->tee_src_pad);
	output->tee_src_pad = NULL;
	output->tee = NULL;
	g_print("matrix_unlink: saida desligada com sucesso.\n");
	return 0;
}

void free_matrix(Matrix* m) {

	if (m == NULL) {
		return;
	}
	
	if (m->pipeline != NULL) {
		gst_element_set_state(m->pipeline, GST_STATE_NULL);
		gst_object_unref(m->pipeline);
		m->pipeline = NULL;
	}

	for (int i = 0; i < m->size; ++i) {
		g_mutex_clear(&m->outputs[i].link_mutex);
	}

	free(m->inputs);
	free(m->outputs);
	free(m->tees);
	free(m);
	
}

#ifdef MATRIX_BUILD_TEST

	int main(int argc, char** argv) {

		matrix_gst_init();
		Matrix* matrix = matrix_srt_init(2, 5000);
		if (matrix == NULL) {
			g_printerr("Erro ao inicializar a matriz.\n");
			return -1;
		}
		set_matrix_playing(matrix);
		g_usleep(30 * G_USEC_PER_SEC); // Aguarda 30 segundos
		close_matrix(matrix);

		return 0;
}

/*
int main(int argc, char** argv) {

	gst_init(NULL, NULL);
	g_print("Inicializando a matriz...\n");
	Matrix* matrix = matrix_srt_init(2, 5000);

	if (matrix == NULL) {
		g_printerr("Erro ao inicializar a matriz.\n");
		return -1;
	}

	g_print("Matriz inicializada com sucesso. Iniciando a pipeline...\n");

	GstStateChangeReturn ret = gst_element_set_state(matrix->pipeline, GST_STATE_PLAYING);
	if (ret == GST_STATE_CHANGE_FAILURE) {
		g_printerr("Não foi possível mudar para o estado PLAYING.\n");
		free_matrix(matrix);
		return -1;
	}
	else if (ret == GST_STATE_CHANGE_NO_PREROLL) {
		g_print("Pipeline está em estado PLAYING, mas não há preroll.\n");
	}
	
	else if (ret == GST_STATE_CHANGE_SUCCESS) {
		g_print("Pipeline mudou para o estado PLAYING com sucesso.\n");
	}
	else if (ret == GST_STATE_CHANGE_ASYNC) {
		g_print("Pipeline está mudando para o estado PLAYING de forma assíncrona.\n");
		// Aguarde até que a mudança de estado seja concluída
		GstBus* bus = gst_element_get_bus(matrix->pipeline);
		GstMessage* msg = gst_bus_timed_pop_filtered(
			bus,
			GST_CLOCK_TIME_NONE,
			static_cast<GstMessageType>(GST_MESSAGE_ASYNC_DONE | GST_MESSAGE_ERROR));

		if (msg != NULL) {
			if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
				GError* err;
				gchar* debug_info;

				gst_message_parse_error(msg, &err, &debug_info);
				g_printerr("Erro recebido do elemento %s: %s\n", GST_OBJECT_NAME(msg->src), err->message);
				g_printerr("Informação de depuração: %s\n", debug_info ? debug_info : "nenhuma");
				g_clear_error(&err);
				g_free(debug_info);

				gst_message_unref(msg);
				gst_object_unref(bus);

              g_printerr("main: erro ao mudar a pipeline para PLAYING.\n");
				return -1;
			}

			else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ASYNC_DONE) {
				g_print("Mudança de estado para PLAYING concluída.\n");
			}
			gst_message_unref(msg);
		}
		gst_object_unref(bus);
	}

	int i = 0;
	int delay_seconds = 30; // Defina o tempo de espera desejado em segundos
	
	while (i < delay_seconds) {
		GstMessage* m;
		m = gst_bus_timed_pop(gst_element_get_bus(matrix->pipeline), 1*1000000000);
		if (m) {
			gst_message_unref(m);
		}
		i++;
		//g_usleep(1 * G_USEC_PER_SEC); // Aguarda 1 segundo
		g_print("Aguardando %d     \r", delay_seconds - i);
	}

	g_print("Alterando link\n");

	int link_result = matrix_link(matrix, 1, 0);
	link_result     = matrix_link(matrix, 0, 1);

	g_print(
		"Resultado da primeira troca: %d\n",
		link_result);

	g_usleep(30 * G_USEC_PER_SEC); // Aguarda 30 segundos
	
	link_result = matrix_link(matrix, 1, 1);
	link_result = matrix_link(matrix, 0, 0);

	g_print(
		"Resultado da segunda troca: %d\n",
		link_result);

	g_print("link alterado\n");

	i = 0;

	while (i < delay_seconds) {
		GstMessage* m;
		m = gst_bus_timed_pop(gst_element_get_bus(matrix->pipeline), 1 * 1000000000);
		if (m) {
			gst_message_unref(m);
		}
		i++;
		//g_usleep(1 * G_USEC_PER_SEC); // Aguarda 1 segundo
		g_print("Aguardando %d     \r", delay_seconds - i);
	}

	g_usleep(1 * G_USEC_PER_SEC); // Aguarda 120 segundos para a transmissão
	g_print("Terminando\n");
	free_matrix(matrix);
	return 0;
}
*/

#endif