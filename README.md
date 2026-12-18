# Matriz SRT com GStreamer

Projeto experimental de uma matriz SRT desenvolvida em C++14 usando GStreamer. O objetivo é receber vários fluxos SRT, direcionar cada entrada para uma saída escolhida dinamicamente e disponibilizar essa funcionalidade posteriormente por meio de uma DLL consumida por Python.

## Objetivo

A matriz possui a mesma quantidade de entradas e saídas. O tamanho da matriz e a porta inicial são definidos pelo programa que utiliza a biblioteca.

Por exemplo:

```text
size = 2
inicial_port = 5000
```

A distribuição das portas é:

| Índice | Entrada | Saída |
|---:|---:|---:|
| 0 | 5000 | 5002 |
| 1 | 5001 | 5003 |

A fórmula usada é:

```text
porta da entrada = inicial_port + índice
porta da saída   = inicial_port + size + índice
```

## Arquitetura da pipeline

Cada entrada possui uma pipeline lógica semelhante a:

```text
srtserversrc -> input queue -> tee -> output queue -> srtserversink
```

- `srtserversrc`: recebe o fluxo SRT da porta de entrada;
- `input queue`: separa o processamento da entrada;
- `tee`: permite direcionar o fluxo para uma saída;
- `output queue`: evita que um sink bloqueie outros ramos;
- `srtserversink`: transmite o fluxo pela porta de saída.

As saídas do `tee` são request pads. Cada ligação deve solicitar um pad com `src_%u` e liberá-lo quando a ligação for removida.

## Redirecionamento

A função de ligação recebe os índices da entrada e da saída:

```cpp
matrix_link(matrix, input, output);
```

Exemplo:

```cpp
matrix_link(matrix, 1, 0);
```

Esse comando direciona a entrada `1` para a saída `0`.

Uma saída que já possui uma ligação deve ser desligada antes de receber uma nova ligação. Para evitar alterar um pad enquanto dados estão sendo processados, o redirecionamento dinâmico deve utilizar um pad probe, normalmente com `GST_PAD_PROBE_TYPE_IDLE` ou `GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM`.

## Estruturas principais

A estrutura `Matrix` mantém:

- o tamanho da matriz;
- os arrays de entradas e saídas;
- a pipeline GStreamer;
- os `tee` usados pelas entradas.

Cada `Input` mantém a porta e o elemento fonte. Cada `Output` mantém a porta, a ligação atual, a fila de saída, o `tee` atual e o request pad utilizado.

Os detalhes internos de GStreamer não devem ser acessados diretamente pelo Python. O ideal é que `Matrix*` seja tratado no Python como um handle opaco.

## Inicialização

Antes de usar os elementos GStreamer, a biblioteca deve inicializar o GStreamer:

```cpp
gst_init(NULL, NULL);
```

Em uma DLL, recomenda-se expor uma função específica para essa finalidade, por exemplo:

```cpp
int matrix_gst_init(void);
```

A inicialização não deve ser feita dentro de `DllMain`. A aplicação Python deve chamar a função de inicialização antes de criar a matriz.

## Liberação de recursos

A matriz deve ser liberada pela função da própria biblioteca:

```cpp
free_matrix(matrix);
```

Regras importantes:

- memória criada com `malloc` ou `calloc` deve ser liberada com `free`;
- objetos GStreamer devem ser liberados com `gst_object_unref`;
- request pads devem ser liberados com `gst_element_release_request_pad` antes de liberar sua referência;
- a pipeline deve ser colocada em `GST_STATE_NULL` antes de ser destruída;
- pads ainda conectados devem ser desligados antes da liberação da matriz.

## Uso como DLL

A função `main` é útil somente para testes em um executável. Para transformar o projeto em DLL, o código de teste deve ser removido do projeto da biblioteca ou compilado condicionalmente.

As funções públicas devem ser exportadas com uma macro semelhante a:

```cpp
#ifdef _WIN32
#ifdef MATRIZ_SRT_DLL_EXPORTS
#define MATRIX_API __declspec(dllexport)
#else
#define MATRIX_API __declspec(dllimport)
#endif
#else
#define MATRIX_API
#endif
```

A interface pública deve utilizar `extern "C"` para evitar o name mangling do C++:

```cpp
#ifdef __cplusplus
extern "C" {
#endif

MATRIX_API Matrix* matrix_srt_init(int size, int inicial_port);
MATRIX_API int matrix_link(Matrix* matrix, int input, int output);
MATRIX_API void free_matrix(Matrix* matrix);

#ifdef __cplusplus
}
#endif
```

O projeto pode continuar sendo implementado em C++, mas a interface exportada deve possuir uma ABI compatível com C para facilitar o uso com `ctypes`, `cffi` ou outra ferramenta de integração com Python.

## Exemplo conceitual em Python

Com `ctypes`, o ponteiro da matriz pode ser tratado como `c_void_p`:

```python
import ctypes

dll = ctypes.CDLL("./matriz_srt_dll.dll")

dll.matrix_gst_init.argtypes = []
dll.matrix_gst_init.restype = ctypes.c_int

dll.matrix_srt_init.argtypes = [ctypes.c_int, ctypes.c_int]
dll.matrix_srt_init.restype = ctypes.c_void_p

dll.matrix_link.argtypes = [
    ctypes.c_void_p,
    ctypes.c_int,
    ctypes.c_int,
]
dll.matrix_link.restype = ctypes.c_int
dll.free_matrix.argtypes = [ctypes.c_void_p]
dll.free_matrix.restype = None

if dll.matrix_gst_init() != 0:
    raise RuntimeError("Falha ao inicializar o GStreamer")

matrix = dll.matrix_srt_init(2, 5000)

if not matrix:
    raise RuntimeError("Falha ao criar a matriz")

if dll.matrix_link(matrix, 0, 1) != 0:
    raise RuntimeError("Falha ao criar a ligação")

# Ao terminar:
dll.free_matrix(matrix)
```

## Dependências

O projeto depende de:

- C++14;
- GStreamer 1.x;
- headers de desenvolvimento do GStreamer;
- bibliotecas do GStreamer disponíveis no sistema;
- elementos SRT instalados e registrados no GStreamer;
- plugin que fornece `srtserversrc` e `srtserversink`.

No Windows, configure a variavel de ambiente
`GSTREAMER_1_0_ROOT_MSVC_X86_64` com a pasta raiz da instalacao MSVC x64 do
GStreamer. O script Python usa a subpasta `bin` para localizar as DLLs.

Para configurar somente na sessao atual do PowerShell:

```powershell
$env:GSTREAMER_1_0_ROOT_MSVC_X86_64 = "C:\gstreamer\1.0\msvc_x86_64"
```

Para configurar permanentemente para o usuario:

```powershell
[Environment]::SetEnvironmentVariable(
    "GSTREAMER_1_0_ROOT_MSVC_X86_64",
    "C:\gstreamer\1.0\msvc_x86_64",
    "User"
)
```

Depois de alterar a variavel permanentemente, reinicie o terminal ou o VS Code
para que o processo Python receba o novo valor. Em outro computador, use o
caminho onde o GStreamer MSVC x64 estiver instalado.

Para confirmar se um elemento está disponível:

```powershell
gst-inspect-1.0 srtserversrc
gst-inspect-1.0 srtserversink
gst-inspect-1.0 tee
gst-inspect-1.0 queue
```

## Diagnóstico

Para habilitar logs básicos do GStreamer:

```powershell
$env:GST_DEBUG="3"
```

Para obter logs mais detalhados dos elementos SRT:

```powershell
$env:GST_DEBUG="srt*:6"
```

Também é importante verificar os retornos de:

```cpp
gst_element_factory_make(...);
gst_element_link(...);
gst_element_link_many(...);
gst_pad_link(...);
gst_pad_unlink(...);
gst_element_set_state(...);
```

Uma pipeline com fontes SRT pode mudar de estado de forma assíncrona ou aguardar conexão de rede. Não é recomendável aguardar `GST_MESSAGE_ASYNC_DONE` com `GST_CLOCK_TIME_NONE`, pois isso pode bloquear indefinidamente quando uma entrada ainda não possui fluxo.

## Próximos passos

- separar o projeto da DLL do projeto executável de testes;
- criar uma API pública estável e exportada;
- ocultar as estruturas internas de GStreamer do header público;
- implementar `matrix_unlink(Matrix*, int output)` para não expor `Output*` ao Python;
- adicionar controle de estado e sincronização para religações dinâmicas;
- armazenar e liberar corretamente todos os request pads;
- adicionar tratamento de erros e mensagens para a camada Python;
- testar múltiplas ligações e desligamentos com a pipeline em `PLAYING`.
