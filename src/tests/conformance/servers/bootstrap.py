import time

from servers import api
from servers.base import HarnessError, ServerAdapter


class BootstrapServer(ServerAdapter):
    name = "bootstrap"

    def __init__(self, base_url="http://127.0.0.1:8090"):
        self.base_url = base_url

    def wait_until_ready(self):
        deadline = time.time() + 180
        while time.time() < deadline:
            try:
                status, _, _ = api.request_json(self.base_url, "GET", "/health")
                if status == 200:
                    return
            except OSError:
                pass
            time.sleep(0.5)
        raise HarnessError("the bootstrap server did not answer on its REST API")

    def put_profile(self, endpoint, profile):
        status, _, text = api.request_json(self.base_url, "PUT", "/api/profiles/" + endpoint,
                                          profile)
        if status not in (200, 201):
            raise HarnessError("the profile of " + endpoint + " failed with the status " +
                               str(status) + ": " + text)

    def has_profile(self, endpoint):
        status, _, _ = api.request_json(self.base_url, "GET", "/api/profiles/" + endpoint)
        return status == 200
