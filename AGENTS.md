# Development environment

Use `/home/earnest/.local/bin/sdc` when setting up this project's Python/Conda
environment. Run it in the project root; it creates `environment.yml`, generates
the local `.envrc`, creates the Mamba/Conda environment and runs `direnv allow`.
If the environment already exists, use `sdc -u`. After changing dependencies in
`environment.yml`, run `sdc -u` to update the environment with pruning.
Use `sdc -v VERSION` to select a Python version; the default is 3.11.
Avoid `sdc -f` unless intentionally recreating the environment.

See [SETUP.md](SETUP.md) for build prerequisites, commands and archive provenance.
