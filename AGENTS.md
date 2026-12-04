# Development environment

Use `/home/earnest/.local/bin/sdc` when setting up this project's Python/Conda
environment. Run it in the project root; it creates `environment.yml`, generates
the local `.envrc`, creates the Mamba/Conda environment and runs `direnv allow`.
If the environment already exists, use `sdc -u`. After changing dependencies in
`environment.yml`, run `sdc -u` to update the environment. `sdc -u` does not
remove packages; add `--prune-env` to remove packages that are no longer listed
in `environment.yml`.
Use `sdc -v VERSION` to select a Python version; the default is 3.11.
Avoid `sdc -f` unless intentionally recreating the environment.

See [SETUP.md](SETUP.md) for build prerequisites, commands and archive provenance.

# Compatibility

No version is stable until Earnest explicitly says so. There are no
milestone builds to stay compatible with. When changing a format, protocol,
command or API:

- don't add compatibility code, migration, version negotiation or feature
  gating for earlier versions unless he asks for it;
- don't treat an earlier milestone's behaviour as a constraint;
- see [no compatibility commitments yet](docs/current-verification.md#no-compatibility-commitments-yet).
