testargs_sources = files('helpers/test-args.c')
testargs_inc = include_directories('helpers')

vfswalk_test = executable(
  'vfswalk-test',
  ['unit/vfs-walk.c', testargs_sources],
  dependencies : [
    criterion_dep,
    libfocis_dep
  ],
  include_directories : [focis_inc, testargs_inc],
)

tarwalk_test = executable(
  'tarwalk-test',
  ['unit/tar-walk.c', testargs_sources],
  dependencies : [
    criterion_dep,
    libfocis_dep
  ],
  include_directories : [focis_inc, testargs_inc],
)

index_test = executable(
  'index-test',
  ['unit/index.c', testargs_sources],
  dependencies : [
    criterion_dep,
    libfocis_dep
  ],
  include_directories : [focis_inc, testargs_inc],
)

test('vfswalk',
  vfswalk_test,
  suite : 'unit',
)

test('tarwalk',
  tarwalk_test,
  suite : 'unit',
)

test('index',
  index_test,
  suite : 'unit',
)
