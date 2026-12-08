"""Repeat Mac's single-input case with its own stock-versus-stock control."""

import collect


def plan(cohort):
    rows = (
        row for row in collect.original_plan(cohort)
        if row["name"] == "distinct-1"
    )
    return [dict(row, attempt=index) for index, row in enumerate(rows, 1)]


if __name__ == "__main__":
    collect.shared.plan = plan
    collect.shared.main()
