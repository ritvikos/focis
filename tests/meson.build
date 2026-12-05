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
    '-DTEST_ASSETS_DIR="@0@"'.format(test_assets_dir),
    '-DTEST_FIXTURE_DIR="@0@"'.format(test_fixture_dir),
  ],
)

test('vfs walk', 
  vfs_walk_test,
  suite : 'unit',
)

hash_test = executable(
  'hash-test',
  'unit/hash.c',
  dependencies: [criterion_dep, libfocis_dep, openssl_dep],
  c_args: ['-D_GNU_SOURCE'],
)

test('hash', hash_test, suite: 'unit')
