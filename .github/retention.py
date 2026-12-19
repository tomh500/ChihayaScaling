"""Preview by default. Only CI push and schedule jobs pass --apply."""
import argparse
import calendar
import json
import os
import re
from datetime import datetime, timezone
from urllib.request import Request, urlopen


ARCHIVE = re.compile(r"ChihayaScaling-\d{4}-\d{2}-\d{2}-(base|dev)-build-\d+\.\d+-x64\.zip")


def cutoff(now):
    year, month = divmod(now.year * 12 + now.month - 4, 12)
    day = min(now.day, calendar.monthrange(year, month + 1)[1])
    return now.replace(year=year, month=month + 1, day=day)


def old(timestamp, before):
    return bool(timestamp) and datetime.fromisoformat(timestamp.replace("Z", "+00:00")) < before


def api(path, method="GET"):
    root = os.environ.get("GITHUB_API_URL", "https://api.github.com")
    request = Request(f"{root}/repos/{os.environ['GITHUB_REPOSITORY']}/{path}", method=method)
    if os.environ.get("GH_TOKEN"):
        request.add_header("Authorization", "Bearer " + os.environ["GH_TOKEN"])
    with urlopen(request, timeout=30) as response:
        if method == "GET":
            return json.load(response)
        if response.status != 204:
            raise RuntimeError(f"{method} {path}: unexpected status {response.status}")


def listing(path):
    # Snapshot all pages before deleting, so offsets cannot skip older entries.
    items = {}
    page = 1
    while True:
        rows = api(f"{path}?per_page=100&page={page}")
        if path == "actions/artifacts":
            rows = rows["artifacts"]
        for row in rows:
            items[row["id"]] = row
        if len(rows) < 100:
            print(f"Scanned {path}: {len(items)}")
            return items.values()
        page += 1


def candidates(release, before, target=None):
    if release["draft"] or not release["prerelease"] or not release["published_at"]:
        return set()
    path = f"releases/{release['id']}"
    if release["tag_name"] == "nightly":
        if target is None:
            assets = listing(path + "/assets")
        elif target.startswith("releases/assets/"):
            assets = [api(target)]
        else:
            return set()
        return {
            f"releases/assets/{item['id']}"
            for item in assets
            if ARCHIVE.fullmatch(item["name"]) and old(item["created_at"], before)
            and old(item["updated_at"], before)
        }
    if not old(release["published_at"], before):
        return set()
    for item in listing(path + "/assets"):
        if not old(item["created_at"], before) or not old(item["updated_at"], before):
            return set()
    return {path}


def run(before, apply):
    print(f"Strictly before {before.isoformat()}, apply={apply}")
    targets = {}
    for item in listing("actions/artifacts"):
        if old(item["created_at"], before):
            targets[f"actions/artifacts/{item['id']}"] = None
    for release in listing("releases"):
        for target in candidates(release, before):
            targets[target] = release["id"]

    failures = 0
    for path, release_id in targets.items():
        print(f"Candidate: {path}")
        if not apply:
            continue
        try:
            # Recheck promotions, new uploads and channel rotation just before deletion.
            if release_id is not None:
                current = api(f"releases/{release_id}")
                if path not in candidates(current, before, path):
                    print(f"Changed, keeping {path}")
                    continue
            api(path, "DELETE")
            print(f"Deleted {path}")
        except (OSError, ValueError, RuntimeError) as error:
            failures += 1
            print(f"::error::Failed {path}: {error}")
    print(f"Candidates: {len(targets)}, failures: {failures}")
    if failures:
        raise RuntimeError("Retention incomplete")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apply", action="store_true")
    run(cutoff(datetime.now(timezone.utc)), parser.parse_args().apply)
