# Changed (2027-01-01, one job for the small checks)

- Python, PowerShell, the lockfile audit, the Renovate entry point and the submodule pins run in the lint job. Each had
  a runner of its own for a check of seconds. `security-audit.yml` keeps its weekly report.
