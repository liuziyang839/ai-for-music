"""Explicit pass, pending and failure accounting for acceptance reports."""


def summarize_results(cases, expected_count=None):
    counts = {"passed": 0, "pending": 0, "failed": 0, "total": len(cases)}
    for name, row in cases.items():
        value = row.get("passed")
        status = row.get("status")
        if status is None:
            status = "passed" if value is True else "failed"
        if status == "pending":
            if value is not None or not row.get("reason"):
                raise ValueError(f"Pending case {name} needs passed=null and a reason")
        elif status == "passed":
            if value is not True:
                raise ValueError(f"Passing case {name} needs passed=true")
        elif status == "failed":
            if value is not False:
                raise ValueError(f"Failed case {name} needs passed=false")
        else:
            raise ValueError(f"Unknown acceptance status {status}")
        counts[status] += 1
    complete = expected_count is None or len(cases) == expected_count
    failed = counts["failed"] > 0
    pending = counts["pending"] > 0 or not complete
    if failed:
        status, passed = "failed", False
    elif pending:
        status, passed = "pending", None
    else:
        status, passed = "passed", True
    return {"summary": counts, "complete": complete,
            "status": status, "passed": passed,
            "accepted": complete and not failed}
