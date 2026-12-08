test_version = executable(
  'test_version',
  'test_version.c',
  dependencies: [common_dep, yyjson_dep],
)

test('version', test_version)
test('apollond-version', apollond, args: ['--version'])
test('apollonctl-version', apollonctl, args: ['--version'])
