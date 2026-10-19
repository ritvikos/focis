project(
  'microtar', 'c',
  version : '0.1.0',
  license : 'MIT',
  default_options : [
    'c_std=c11',
    'warning_level=1',
  ],
)

microtar_inc = include_directories('src')

microtar_lib = static_library(
  'microtar',
  'src/microtar.c',
  include_directories : microtar_inc,
  install: false,
)

microtar_dep = declare_dependency(
  link_with : microtar_lib,
  include_directories : microtar_inc,
)
