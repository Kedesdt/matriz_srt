import ctypes
import os
import time
from pathlib import Path

project_dir = Path(__file__).resolve().parent
dll_folder = project_dir / "x64" / "Dll"
dll_search_path = os.add_dll_directory(str(dll_folder))

gstreamer_root = os.environ.get("GSTREAMER_1_0_ROOT_MSVC_X86_64")
if not gstreamer_root:
    raise RuntimeError(
        "Defina a variavel de ambiente GSTREAMER_1_0_ROOT_MSVC_X86_64 "
        "com o caminho raiz do GStreamer."
    )

gstreamer_bin = Path(gstreamer_root) / "bin"
if not gstreamer_bin.is_dir():
    raise FileNotFoundError(
        f"A pasta bin do GStreamer nao foi encontrada: {gstreamer_bin}"
    )

gstreamer_search_path = os.add_dll_directory(str(gstreamer_bin))
dll = ctypes.CDLL(str(dll_folder / "matriz_srt_dll.dll"))

dll.matrix_gst_init.argtypes = []
dll.matrix_gst_init.restype = ctypes.c_int

dll.matrix_srt_init.argtypes = [
    ctypes.c_int,
    ctypes.c_int,
]
dll.matrix_srt_init.restype = ctypes.c_void_p

dll.matrix_link.argtypes = [
    ctypes.c_void_p,
    ctypes.c_int,
    ctypes.c_int,
]
dll.matrix_link.restype = ctypes.c_int

dll.set_matrix_playing.argtypes = [
    ctypes.c_void_p,
]
dll.set_matrix_playing.restype = ctypes.c_int


matrix = None

def test():

    if dll.matrix_gst_init() != 0:
        raise RuntimeError("Nao foi possivel inicializar o GStreamer")

    matrix = dll.matrix_srt_init(2, 5000)

    if not matrix:
        raise RuntimeError("Nao foi possivel criar a matriz")

    dll.set_matrix_playing(matrix)

    for i in range(2):
        for j in range(2):
            time.sleep(5)
            result = dll.matrix_link(matrix, i, j)
            if result != 0:
                print(f"Falha ao criar a ligacao de {i} para {j}")

    print("Aguardando 30 segundos antes de fechar a matriz...")

    time.sleep(30)

    dll.close_matrix(matrix)

def create_matrix(size, port):
    global matrix
    dll.matrix_gst_init()
    matrix = dll.matrix_srt_init(size, port)
    if not matrix:
        raise RuntimeError("Nao foi possivel criar a matriz")
    return matrix

def link_matrix(src, dst):
    global matrix

    if matrix is None:
        raise RuntimeError("Matriz nao inicializada. Chame create_matrix primeiro.")

    result = dll.matrix_link(matrix, src, dst)
    if result != 0:
        raise RuntimeError(f"Falha ao criar a ligacao de {src} para {dst}")

def close_matrix():
    global matrix
    if matrix:
        dll.close_matrix(matrix)
        dll.free_matrix(matrix)
        matrix = None

    if __name__ == "main":
        test()
