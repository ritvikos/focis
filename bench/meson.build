bench_bins = []
foreach impl : ['scapegoat', 'rb']
  args = ['-O2', '-DNDEBUG', '-DTREE_STATS', '-D_POSIX_C_SOURCE=200809L']
  if cc.has_argument('-fstack-usage')
    args += '-fstack-usage'
  endif
  source = '../src/tree.c'
  if impl == 'rb'
    args += '-DTREE_RB'
    source = '../src/tree_rb.c'
  endif
  # Override the project selection: both binaries must have matching headers.
  if get_option('tree_impl') == 'rb' and impl == 'scapegoat'
    args += '-UTREE_RB'
  endif
  bench_bins += executable(
    'tree-bench-' + impl,
    ['tree_bench.c', source],
    include_directories: focis_inc,
    c_args: args,
    dependencies: cc.find_library('m'),
    build_by_default: false,
  )
endforeach
python = find_program('python3')
run_target('bench',
  command: [python, files('run.py'), '--scapegoat', bench_bins[0],
            '--rb', bench_bins[1], '--output', meson.current_source_dir() / 'results.csv'],
)
