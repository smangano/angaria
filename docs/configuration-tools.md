# Convert and validate a configuration

Build `angaria_config`. The build also copies the Python converter and its parser module next to the executable. Use the validator to check an existing TOML file.

```sh
cmake --build build --target angaria_config
./build/angaria_config validate settings.toml
python3 ./build/angaria_convert.py json settings.json converted.toml
python3 ./build/angaria_convert.py xml settings.xml converted-from-xml.toml
```

Use the same converter with `yaml` for YAML input. Install the pinned PyYAML dependency into the Python environment running the converter. This pin requires Python 3.10 or later. Use `--validator PATH` when the validator is in a different location. JSON and XML use Python’s standard library. [PyYAML package](https://pypi.org/project/PyYAML/6.0.4/) · [Pinned requirements](../tools/configuration-requirements.txt)

```sh
python3 -m venv build/config-env
build/config-env/bin/python -m pip install -r tools/configuration-requirements.txt
build/config-env/bin/python ./build/angaria_convert.py yaml settings.yaml converted-from-yaml.toml
```

These tools validate standalone Session creation configurations. Validation checks the common TOML schema, references, native profile support and the byte budget for Session creation. The first declared Process Task is the default creator. Pass its replacement explicitly as `angaria_config validate FILE CREATOR` or `angaria_convert.py --creator CREATOR FORMAT INPUT OUTPUT`. The creator must be a configured Process Task. Validation is a preflight for a creation plan. Creating a Session separately checks destination availability and filesystem access.

The converter writes the entire result beside the destination, validates it through `angaria_config`, and publishes the new file after validation succeeds. Use a fresh output name in an existing directory on a filesystem that supports hard links. An existing file or symbolic link is preserved. Relative `session.directory` values become absolute paths based on the input file's parent directory. The converter preserves the directory's final component and trailing slash so the native validator can reject invalid directory names before publishing the TOML.

## Supported input

Each format describes the same table and array structure as the [TOML schema](configuration.md). Declaration arrays and ordered Field or destination lists retain their order. Scalar types remain distinct. For example, a string containing a number will still be a string in TOML. Map keys must use the configuration key syntax. Input files must be UTF-8 and at most 16 MiB, with up to 32 levels of converted data.

- **JSON** uses objects, arrays, strings, booleans, and finite numbers. Duplicate keys and `null` are errors. Integers must fit a signed 64-bit TOML integer. Floating-point values use the native binary64 range.
- **YAML** uses one document in the supported YAML 1.2 scalar subset. Boolean spellings are `true` and `false`, with their title-case and uppercase forms also accepted. Integer notation can be signed decimal or use `0x` or `0o`. Decimal and exponent forms represent floats. Quote a scalar to preserve it as text. Duplicate keys, anchors, aliases, merge keys, custom tags, unquoted timestamps, and null or non-finite scalars produce errors.
- **XML** uses a `<configuration>` root. Child element names are configuration keys. A leaf defaults to a string, and a wrapper with named children defaults to a table. Use `type="integer"` for decimal integers, `type="float"` for decimal or exponent notation, `type="boolean"` for `true` and `false` and `type="table"` for an empty table. An array has `type="array"` and contains only `<item>` elements. A mapping inside an item follows the same rules. Repeated keys, mixed content, namespaces, document types and custom entities produce errors.

For example, this XML represents the `session` table and the `tasks` declaration array.

```xml
<configuration>
  <config_version type="integer">1</config_version>
  <session>
    <name>Converted Session</name>
    <directory>sample-session</directory>
    <max_log_bytes type="integer">4194304</max_log_bytes>
  </session>
  <limits>
    <tasks type="integer">1</tasks>
    <queues type="integer">0</queues>
    <source_sets type="integer">0</source_sets>
    <publishing_sets type="integer">0</publishing_sets>
    <memberships_per_set type="integer">0</memberships_per_set>
    <fields type="integer">0</fields>
    <message_schemas type="integer">0</message_schemas>
    <symbols type="integer">0</symbols>
    <string_pool_bytes type="integer">0</string_pool_bytes>
  </limits>
  <tasks type="array">
    <item>
      <name>Setup</name>
    </item>
  </tasks>
</configuration>
```

The native loader checks the settings after conversion, including version-specific Field declarations and the relationships among Tasks, Queues, Sources and Publishing sets. [Primer walkthrough](primer.md#40-convert-and-validate-a-configuration)
