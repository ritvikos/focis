project(
  'focis', 'c',
  version : '0.1.0',
  meson_version: '>=0.56.0',
  subproject_dir : 'third_party',
  default_options : [
    'c_std=c11',
    'warning_level=2',
    'buildtype=debugoptimized',
  ]
)

cc = meson.get_compiler('c')

focis_inc = include_directories('include')
tree_args = []
tree_source = 'tree.c'
if get_option('tree_impl') == 'rb'
  tree_args = ['-DTREE_RB']
  tree_source = 'tree_rb.c'
endif
add_project_arguments(tree_args, language: 'c')

zlib_dep = dependency('zlib', fallback : ['zlib', 'zlib_dep'])

openssl_dep = dependency('libcrypto')

microtar_dep = dependency('microtar', fallback : ['microtar', 'microtar_dep'])

if get_option('tests')
  criterion_lib = cc.find_library('criterion', required : false)
  if criterion_lib.found()
    criterion_dep = declare_dependency(dependencies : criterion_lib)
  else
    criterion_dep = dependency('criterion', fallback : ['criterion', 'criterion_dep'])
  endif
endif

subdir('src')

if get_option('tests')
  subdir('tests')
endif

subdir('bench')
