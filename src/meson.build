libfocis_c_args = []
if host_machine.system() == 'linux'
  libfocis_c_args += '-D_GNU_SOURCE'
else
  error('libfocis requires linux; wip: posix-portability (_POSIX_C_SOURCE)')
endif

libfocis_sources = files(
  'walk.c',
  'util.c',
  'unpack.c',
  'archive.c',
  'hash.c',
  'idx.c',
  'epoch.c',
  'tree.c',
  'index.c',
)

libfocis_lib = static_library(
  'libfocis', 
  libfocis_sources, 
  include_directories : focis_inc,
  c_args : libfocis_c_args,
  dependencies: [zlib_dep, microtar_dep, openssl_dep, threads_dep],
)

libfocis_dep = declare_dependency(
  link_with : libfocis_lib,
  include_directories : focis_inc
)

executable(
  'focis', 
  'main.c',
  link_with : libfocis_lib,
  dependencies: [libfocis_dep]
)
