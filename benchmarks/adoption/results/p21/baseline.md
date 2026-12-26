# MoolBase first-run setup

The optional `moolbase init` command configures and starts the **real native C++ MoolBase server** inside Docker. This is an evaluation installer, not a hosted service or a browser dashboard.

## Installation (once this branch is merged)

Requires Python 3.9+, Git, Docker Desktop / Docker Engine with Docker Compose v2. Install the launcher from a source checkout:

    python -m pip install .
    moolbase init

For a source-free command installation after merge, use:

    pipx install 'git+https://github.com/rastogivaibhav/MoolBase.git'
    moolbase init

On Windows, the standard Python package console entrypoint is installed as `moolbase.exe`; ensure your Python scripts directory is on PATH. You can use `py -m pip install .` to install from a checkout.

By default this generates a new 256-bit API key and saves `~/.moolbase/.env` privately, creates `~/.moolbase/compose.yaml`, pulls `docker.io/vaibhavrastogi90/moolbase:0.6.0-audit.3`, then requests container startup using Docker Compose. The Docker Hub tag **must be published first**; until then the pull will fail without losing the locally generated key. The audit.3 version predates the server and storage
