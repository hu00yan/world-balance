#!/usr/bin/env python3
"""minio_driver.py -- MinIO server + small S3 put/get flow.

usage: minio_driver.py [api_port] [console_port]

Starts `minio server ./data` on 127.0.0.1, waits for /minio/health/live, then
creates a bucket, PUTs four objects, GETs three of them back, lists the bucket,
and stops the server. Prints one summary line.
"""
import os
import signal
import subprocess
import sys
import time
import urllib.request

import boto3
from botocore.config import Config

MINIO = os.environ.get("MINIO_BIN", os.path.join(os.path.dirname(os.path.abspath(__file__)), "minio"))
ACCESS = "minioadmin"
SECRET = "minioadmin"


def wait_health(port, attempts=200000):
    # attempt-counted, not clock-counted: under wb's virtual clock a
    # time.time() budget expires after a few thousand syscalls
    url = "http://127.0.0.1:%d/minio/health/live" % port
    for _ in range(attempts):
        try:
            with urllib.request.urlopen(url, timeout=1) as r:
                if r.status == 200:
                    return True
        except Exception:
            pass
        time.sleep(0.05)
    return False


def kill_group(pid, sig):
    try:
        os.killpg(pid, sig)
    except ProcessLookupError:
        pass


def main():
    api = int(sys.argv[1]) if len(sys.argv) > 1 else 9000
    console = int(sys.argv[2]) if len(sys.argv) > 2 else api + 1
    cwd = os.getcwd()
    data = os.path.join(cwd, "data")
    os.makedirs(data, exist_ok=True)

    env = dict(os.environ)
    env.update(
        {
            "MINIO_ROOT_USER": ACCESS,
            "MINIO_ROOT_PASSWORD": SECRET,
            "MINIO_BROWSER": "off",
            "MINIO_UPDATE": "off",
            "HOME": cwd,
        }
    )
    srv = subprocess.Popen(
        [MINIO, "server", data, "--address", "127.0.0.1:%d" % api,
         "--console-address", "127.0.0.1:%d" % console],
        env=env,
        cwd=cwd,
        start_new_session=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )

    if not wait_health(api):
        print("MINIO_TIMEOUT port=%d" % api)
        kill_group(srv.pid, signal.SIGKILL)
        return 3
    try:
        return run_workload(api, srv)
    except BaseException:
        import traceback

        traceback.print_exc()
        kill_group(srv.pid, signal.SIGKILL)
        return 4


def run_workload(api, srv):
    s3 = boto3.client(
        "s3",
        endpoint_url="http://127.0.0.1:%d" % api,
        aws_access_key_id=ACCESS,
        aws_secret_access_key=SECRET,
        region_name="us-east-1",
        config=Config(s3={"addressing_style": "path"}, retries={"max_attempts": 1}),
    )

    s3.create_bucket(Bucket="wbucket")
    payloads = {
        "alpha.txt": b"alpha-one\n",
        "dir/beta.txt": b"beta-two\n",
        "gamma.bin": bytes(range(16)),
        "delta.txt": b"delta-four\n",
    }
    ok = 0
    for name in ("alpha.txt", "dir/beta.txt", "gamma.bin", "delta.txt"):
        s3.put_object(Bucket="wbucket", Key=name, Body=payloads[name])
        ok += 1
        print("PUT %s len=%d" % (name, len(payloads[name])))

    for name in ("alpha.txt", "dir/beta.txt", "gamma.bin"):
        r = s3.get_object(Bucket="wbucket", Key=name)
        body = r["Body"].read()
        good = body == payloads[name]
        ok += 1 if good else 0
        print("GET %s len=%d match=%s" % (name, len(body), good))

    listing = s3.list_objects_v2(Bucket="wbucket")
    keys = [o["Key"] for o in listing.get("Contents", [])]
    print("LIST %s" % ",".join(keys))

    kill_group(srv.pid, signal.SIGTERM)
    try:
        srv.wait(timeout=20)
    except subprocess.TimeoutExpired:
        kill_group(srv.pid, signal.SIGKILL)
        srv.wait()

    print("minio_ops=%d exit=%d" % (ok, srv.returncode or 0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
