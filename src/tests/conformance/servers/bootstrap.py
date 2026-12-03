from servers import api
from servers.base import HarnessError

BOOTSTRAP_COAP_PORT = 5783
BOOTSTRAP_HTTP_URL = "http://127.0.0.1:8090"


class BootstrapServer:
    name = "bootstrap"

    def __init__(self, base_url=BOOTSTRAP_HTTP_URL):
        self.base_url = base_url

    def wait_until_ready(self):
        api.wait_for_health(self.base_url, 180,
                            "the bootstrap server did not answer on its REST API")

    def put_profile(self, endpoint, profile):
        status, _, text = api.request_json(self.base_url, "PUT", "/api/profiles/" + endpoint,
                                          profile)
        if status not in (200, 201):
            raise HarnessError("the profile of " + endpoint + " failed with the status " +
                               str(status) + ": " + text)

    def get_profile(self, endpoint):
        status, document, text = api.request_json(self.base_url, "GET",
                                                   "/api/profiles/" + endpoint)
        if status != 200 or document is None:
            raise HarnessError("the bootstrap server carries no profile for the endpoint " +
                               endpoint + ": " + text)
        return document.get("profile")
