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

foreach name : ['tree', 'index-ops']
  exe = executable(
    name + '-test',
    'unit' / name + '.c',
    dependencies: [criterion_dep, libfocis_dep, openssl_dep],
    include_directories : focis_inc,
    c_args : ['-D_GNU_SOURCE'],
  )
  test(name, exe, suite : 'unit')
endforeach
