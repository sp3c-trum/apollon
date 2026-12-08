project(
  'apollon',
  'c',
  version: '0.1.0',
  license: 'MIT',
  meson_version: '>=1.3.0',
  default_options: [
    'c_std=c17',
    'warning_level=3',
    'werror=true',
    'b_lundef=false',
  ],
)

subdir('common')
subdir('platform')
subdir('daemon')
subdir('client-cli')
subdir('tests')
