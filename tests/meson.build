test_assets_dir = meson.current_source_dir() / 'assets'
test_fixture_dir = meson.current_source_dir() / 'unit' / 'parent'

vfs_walk_test = executable(
  'vfs-walk-test',
  'unit/vfs-walk.c',
  dependencies: [
    criterion_dep, 
    libfocis_dep
  ],
  include_directories : focis_inc,
  c_args: [
    '-D_GNU_SOURCE',
    '-DTEST_ASSETS_DIR="@0@"'.format(test_assets_dir),
    '-DTEST_FIXTURE_DIR="@0@"'.format(test_fixture_dir),
  ],
)

test('vfs walk', 
  vfs_walk_test,
  suite : 'unit',
)

foreach name : ['idx', 'tree-ops', 'tree-index']
  exe = executable(
    name + '-test',
    'unit' / name + '.c',
    dependencies: [criterion_dep, libfocis_dep, openssl_dep, threads_dep],
    include_directories : focis_inc,
    c_args: [
      '-D_GNU_SOURCE',
      '-DTEST_FIXTURE_DIR="@0@"'.format(test_fixture_dir),
    ],
  )
  test(name, exe, suite : 'unit')
endforeach

tree_stress = executable(
  'tree-stress',
  'stress/tree-stress.c',
  dependencies: [libfocis_dep, openssl_dep, threads_dep],
  include_directories : focis_inc,
  c_args : ['-D_GNU_SOURCE'],
)

test('tree stress', tree_stress, args : ['8', '3'], suite : 'stress', timeout : 120)
