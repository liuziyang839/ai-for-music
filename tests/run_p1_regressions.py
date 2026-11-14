"""Compatible P1 entry point forwarding to the full-tier regression runner."""
from regression_suites import SUITES
from run_regressions import main, resume_prefix as _resume_prefix


def resume_prefix(prior_path, start_name, executable_sha256):
    return _resume_prefix(prior_path, start_name, executable_sha256, SUITES)


if __name__ == '__main__':
    raise SystemExit(main())
