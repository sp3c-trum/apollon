version_conf = configuration_data()
version_conf.set_quoted('APOLLON_VERSION', meson.project_version())

version_h = configure_file(
  input: 'version.h.in',
  output: 'version.h',
  configuration: version_conf,
)

# yyjson zawsze z subprojektu (subprojects/yyjson.wrap), nigdy z systemu.
subproject('yyjson', default_options: ['default_library=static'])
yyjson_dep = dependency('yyjson')

common_dep = declare_dependency(
  sources: version_h,
  include_directories: include_directories('.'),
)
