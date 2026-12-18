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

focis_inc = include_directories('include', 'third_party/openbsd')

libarchive_dep = dependency('libarchive',
  version : '>=3.6.0',
  required : false,
)

if not libarchive_dep.found()
  libarchive_lib = cc.find_library('archive', required : false, has_headers : ['archive.h'])
  if libarchive_lib.found()
    libarchive_dep = declare_dependency(dependencies : libarchive_lib)
  else
    libarchive_dep = dependency('libarchive',
      version : '>=3.6.0',
      fallback : 'libarchive',
      default_options : ['tests=disabled', 'progs=[]'],
      required : true,
    )
  endif
endif

if get_option('tests')
  criterion_lib = cc.find_library('criterion', required : false)
  if criterion_lib.found()
    criterion_dep = declare_dependency(dependencies : criterion_lib)
  else
    criterion_dep = dependency('criterion', fallback : ['criterion', 'criterion'])
  endif
endif

cwalk_dep = dependency('cwalk',
  static: true,
  fallback : ['cwalk', 'cwalk_dep'],
  required : true,
)

subdir('src')

if get_option('tests')
  subdir('tests')
endif
