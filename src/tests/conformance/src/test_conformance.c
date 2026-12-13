#include <zephyr/ztest.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <sirena/lwm2m/object_registry.h>
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#include <sirena/lwm2m/firmware_update.h>
#endif
#include <sirena/lwm2m/bootstrap.h>
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/transport.h>
#include <string.h>

#define HARNESS_OBJECT_ID 3U
#define HARNESS_SECURITY_OBJECT_ID 0U
#define HARNESS_SECURITY_URI_RESOURCE 0U
#define HARNESS_SECURITY_BOOTSTRAP_RESOURCE 1U
#define HARNESS_INSTANCE_ID 0U
#define HARNESS_MANUFACTURER_RESOURCE_ID 0U
#define HARNESS_MODEL_RESOURCE_ID 1U
#define HARNESS_SERIAL_RESOURCE_ID 2U
#define HARNESS_FIRMWARE_RESOURCE_ID 3U
#define HARNESS_REBOOT_RESOURCE_ID 4U
#define HARNESS_BATTERY_RESOURCE_ID 9U
#define HARNESS_UTC_OFFSET_RESOURCE_ID 14U
#define HARNESS_RETRY_INTERVAL_MS 500
#define HARNESS_UTC_OFFSET_MAX 64U

static K_MUTEX_DEFINE(harness_lock);
static bool harness_command_handled;
static uint16_t harness_command_object_id;
static uint16_t harness_command_instance_id;
static uint16_t harness_command_resource_id;
static uint32_t harness_notifications;

static void harness_execute_handler(uint16_t object_id, uint16_t instance_id,
                                   uint16_t resource_id, void *user_data)
{
	(void)user_data;

	k_mutex_lock(&harness_lock, K_FOREVER);
	harness_command_handled = true;
	harness_command_object_id = object_id;
	harness_command_instance_id = instance_id;
	harness_command_resource_id = resource_id;
	k_mutex_unlock(&harness_lock);

	printk("sirena lwm2m conformance harness: the command %u/%u/%u was received\n", object_id,
	       instance_id, resource_id);
}

static bool harness_command_seen(uint16_t *object_id, uint16_t *instance_id,
				 uint16_t *resource_id)
{
	bool seen;

	k_mutex_lock(&harness_lock, K_FOREVER);
	seen = harness_command_handled;
	if (seen) {
		*object_id = harness_command_object_id;
		*instance_id = harness_command_instance_id;
		*resource_id = harness_command_resource_id;
	}
	k_mutex_unlock(&harness_lock);

	return seen;
}

static uint32_t harness_notification_count(void)
{
	uint32_t count;

	k_mutex_lock(&harness_lock, K_FOREVER);
	count = harness_notifications;
	k_mutex_unlock(&harness_lock);

	return count;
}

static int harness_set_device_string(uint16_t resource_id, const char *value)
{
	return sirena_lwm2m_set_string(HARNESS_OBJECT_ID, HARNESS_INSTANCE_ID, resource_id, value);
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static uint8_t harness_firmware_package[CONFIG_SIRENA_LWM2M_FIRMWARE_PACKAGE_SIZE_MAX];
static size_t harness_firmware_total;
static size_t harness_firmware_received;
static size_t harness_firmware_kept;
static size_t harness_firmware_received_checksum;
static size_t harness_firmware_kept_checksum;
static size_t harness_firmware_chunks;
static bool harness_firmware_completed;
static enum sirena_lwm2m_firmware_update_result harness_firmware_failure;

static int harness_notify_firmware_state(void)
{
	return sirena_lwm2m_notify_resource(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
	                                    SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE);
}

static void harness_firmware_begin(size_t total_size, void *user_data)
{
	int rc;

	(void)user_data;

	k_mutex_lock(&harness_lock, K_FOREVER);
	harness_firmware_total = total_size;
	harness_firmware_received = 0U;
	harness_firmware_kept = 0U;
	harness_firmware_received_checksum = 0U;
	harness_firmware_kept_checksum = 0U;
	harness_firmware_chunks = 0U;
	harness_firmware_completed = false;
	harness_firmware_failure = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
	k_mutex_unlock(&harness_lock);

	memset(harness_firmware_package, 0, sizeof(harness_firmware_package));

	printk("sirena lwm2m conformance harness: the firmware transfer began with %u bytes\n",
	       (unsigned)total_size);

	rc = harness_notify_firmware_state();
	if (rc < 0) {
	    printk("sirena lwm2m conformance harness: the firmware state notification failed: %d\n", rc);
	}
}

static void harness_firmware_chunk(const void *data, size_t length, void *user_data)
{
	const uint8_t *bytes = data;
	size_t i;

	(void)user_data;

	k_mutex_lock(&harness_lock, K_FOREVER);

	for (i = 0U; i < length; ++i) {
	    harness_firmware_received_checksum += bytes[i];
	}

	if (harness_firmware_kept + length <= sizeof(harness_firmware_package)) {
	    memcpy(&harness_firmware_package[harness_firmware_kept], data, length);

	    for (i = 0U; i < length; ++i) {
	        harness_firmware_kept_checksum += bytes[i];
	    }

	    harness_firmware_kept += length;
	}

	harness_firmware_received += length;
	harness_firmware_chunks++;

	k_mutex_unlock(&harness_lock);
}

static void harness_firmware_complete(void *user_data)
{
	int rc;

	(void)user_data;

	k_mutex_lock(&harness_lock, K_FOREVER);
	harness_firmware_completed = true;
	k_mutex_unlock(&harness_lock);

	printk("sirena lwm2m conformance harness: the firmware package completed with %u bytes\n",
	       (unsigned)harness_firmware_received);

	rc = harness_notify_firmware_state();
	if (rc < 0) {
	    printk("sirena lwm2m conformance harness: the firmware state notification failed: %d\n", rc);
	}
}

static bool harness_firmware_install(const char *name, const char *version, void *user_data)
{
	enum sirena_lwm2m_firmware_update_result result;
	int rc;

	(void)user_data;
	(void)name;
	(void)version;

	k_mutex_lock(&harness_lock, K_FOREVER);
	if (harness_firmware_kept != harness_firmware_received) {
	    result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE;
	} else if (harness_firmware_total > 0U &&
	           harness_firmware_received != harness_firmware_total) {
	    result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE;
	} else if (harness_firmware_kept_checksum != harness_firmware_received_checksum) {
	    result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE;
	} else {
	    result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
	}
	k_mutex_unlock(&harness_lock);

	rc = harness_notify_firmware_state();
	if (rc < 0) {
	    printk("sirena lwm2m conformance harness: the firmware state notification failed: %d\n", rc);
	}

	(void)sirena_lwm2m_firmware_update_report_result(result);

	rc = harness_notify_firmware_state();
	if (rc < 0) {
	    printk("sirena lwm2m conformance harness: the firmware state notification failed: %d\n", rc);
	}

	return result == SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
}

static void harness_firmware_fail(enum sirena_lwm2m_firmware_update_result result,
	                             void *user_data)
{
	(void)user_data;

	k_mutex_lock(&harness_lock, K_FOREVER);
	harness_firmware_failure = result;
	k_mutex_unlock(&harness_lock);

	printk("sirena lwm2m conformance harness: the firmware transfer failed with the result %d\n",
	       (int)result);
}

static struct sirena_lwm2m_firmware_update_callbacks harness_firmware_callbacks = {
	.begin = harness_firmware_begin,
	.chunk = harness_firmware_chunk,
	.complete = harness_firmware_complete,
	.install = harness_firmware_install,
	.fail = harness_firmware_fail,
};
#endif

static int harness_prepare(void)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = CONFIG_SIRENA_LWM2M_CONFORMANCE_SERVER_URI,
		.security_mode = SIRENA_LWM2M_SECURITY_MODE_NOSEC,
		.short_server_id = 1U,
		.lifetime = CONFIG_SIRENA_LWM2M_CONFORMANCE_LIFETIME,
		.binding = CONFIG_SIRENA_LWM2M_CONFORMANCE_BINDING,
	};
	int rc;

	rc = sirena_lwm2m_registry_init();
	if (rc != 0) {
		printk("sirena lwm2m conformance harness: the registry failed: %d\n", rc);
		return rc;
	}

	rc = sirena_lwm2m_objects_init();
	if (rc != 0) {
		printk("sirena lwm2m conformance harness: the objects failed: %d\n", rc);
		return rc;
	}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_CONFORMANCE_BOOTSTRAP)
	{
		struct sirena_lwm2m_provisioning bootstrap_account = provisioning;

		bootstrap_account.server_uri = CONFIG_SIRENA_LWM2M_CONFORMANCE_BOOTSTRAP_URI;

		rc = sirena_lwm2m_provision_instance(&bootstrap_account, 1U, true);
	}
#else
	rc = sirena_lwm2m_provision(&provisioning);
#endif
	if (rc != 0) {
		printk("sirena lwm2m conformance harness: the provisioning failed: %d\n", rc);
		return rc;
	}

	rc = harness_set_device_string(HARNESS_MANUFACTURER_RESOURCE_ID, "Sirena");
	if (rc != 0) {
		return rc;
	}

	rc = harness_set_device_string(HARNESS_MODEL_RESOURCE_ID, "sirena-conformance");
	if (rc != 0) {
		return rc;
	}

	rc = harness_set_device_string(HARNESS_SERIAL_RESOURCE_ID, "sirena-conformance-0001");
	if (rc != 0) {
		return rc;
	}

	rc = harness_set_device_string(HARNESS_FIRMWARE_RESOURCE_ID, "1.0.0");
	if (rc != 0) {
		return rc;
	}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
	rc = sirena_lwm2m_firmware_update_register(&harness_firmware_callbacks, NULL);
	if (rc != 0) {
		return rc;
	}

	rc = sirena_lwm2m_firmware_update_set_package_info("sirena-conformance", "1.0.0");
	if (rc != 0) {
		return rc;
	}

	{
		struct sirena_lwm2m_resource_attributes attributes = {
			.has_pmin = true,
			.pmin = 0U,
		};

		rc = sirena_lwm2m_set_resource_attributes(SIRENA_LWM2M_FIRMWARE_UPDATE_OBJECT_ID, 0U,
							 SIRENA_LWM2M_FIRMWARE_UPDATE_STATE_RESOURCE,
							 &attributes);
		if (rc != 0) {
			printk("sirena lwm2m conformance harness: the firmware state attributes failed: %d\n",
			       rc);
			return rc;
		}
	}
#endif

	rc = sirena_lwm2m_set_execute_handler(harness_execute_handler, NULL);
	if (rc != 0) {
		printk("sirena lwm2m conformance harness: the execute handler failed: %d\n", rc);
		return rc;
	}

	rc = sirena_lwm2m_transport_set_endpoint_name(CONFIG_SIRENA_LWM2M_CONFORMANCE_ENDPOINT_NAME);
	if (rc != 0) {
		printk("sirena lwm2m conformance harness: the endpoint name failed: %d\n", rc);
		return rc;
	}

	return 0;
}

static int harness_register(void)
{
	int64_t deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_CONFORMANCE_REGISTRATION_TIMEOUT_MS;
	int rc;

	do {
		rc = sirena_lwm2m_transport_register();
		if (rc == 0) {
			return 0;
		}

		printk("sirena lwm2m conformance harness: the registration failed: %d\n", rc);
		k_sleep(K_MSEC(HARNESS_RETRY_INTERVAL_MS));
	} while (k_uptime_get() < deadline);

	return rc;
}

static int harness_publish_telemetry(void)
{
	struct sirena_lwm2m_value value = {
		.type = SIRENA_LWM2M_VALUE_INTEGER,
	};
	int rc;

	value.data.integer = CONFIG_SIRENA_LWM2M_CONFORMANCE_TELEMETRY_VALUE;

	rc = sirena_lwm2m_set_value(HARNESS_OBJECT_ID, HARNESS_INSTANCE_ID,
				    HARNESS_BATTERY_RESOURCE_ID, &value);
	if (rc != 0) {
		printk("sirena lwm2m conformance harness: the telemetry value failed: %d\n", rc);
		return rc;
	}

	rc = sirena_lwm2m_notify_resource(HARNESS_OBJECT_ID, HARNESS_INSTANCE_ID,
					  HARNESS_BATTERY_RESOURCE_ID);
	if (rc < 0) {
		printk("sirena lwm2m conformance harness: the notification failed: %d\n", rc);
		return rc;
	}

	k_mutex_lock(&harness_lock, K_FOREVER);
	harness_notifications += (uint32_t)rc;
	k_mutex_unlock(&harness_lock);

	printk("sirena lwm2m conformance harness: the telemetry %lld was sent to %d observers\n",
	       (long long)value.data.integer, rc);

	return 0;
}

static bool harness_write_applied(void)
{
	char value[HARNESS_UTC_OFFSET_MAX];
	size_t length = sizeof(value);

	if (sirena_lwm2m_get_string(HARNESS_OBJECT_ID, HARNESS_INSTANCE_ID,
				     HARNESS_UTC_OFFSET_RESOURCE_ID, value, &length) != 0) {
		return false;
	}

	return strcmp(value, CONFIG_SIRENA_LWM2M_CONFORMANCE_WRITE_VALUE) == 0;
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
static bool harness_firmware_transferred(void)
{
	bool completed;
	size_t received;
	size_t chunks;

	k_mutex_lock(&harness_lock, K_FOREVER);
	completed = harness_firmware_completed;
	received = harness_firmware_received;
	chunks = harness_firmware_chunks;
	k_mutex_unlock(&harness_lock);

	return completed && received == CONFIG_SIRENA_LWM2M_CONFORMANCE_FIRMWARE_PACKAGE_SIZE &&
	       chunks > 1U;
}

static size_t harness_firmware_bytes_received(void)
{
	size_t received;

	k_mutex_lock(&harness_lock, K_FOREVER);
	received = harness_firmware_received;
	k_mutex_unlock(&harness_lock);

	return received;
}

static enum sirena_lwm2m_firmware_update_result harness_firmware_failure_result(void)
{
	enum sirena_lwm2m_firmware_update_result failure;

	k_mutex_lock(&harness_lock, K_FOREVER);
	failure = harness_firmware_failure;
	k_mutex_unlock(&harness_lock);

	return failure;
}
#else
static bool harness_firmware_transferred(void)
{
	return true;
}
#endif

ZTEST_SUITE(sirena_lwm2m_conformance, NULL, NULL, NULL, NULL, NULL);

ZTEST(sirena_lwm2m_conformance, test_the_client_registers_publishes_telemetry_and_takes_a_command)
{
	uint16_t object_id = 0U;
	uint16_t instance_id = 0U;
	uint16_t resource_id = 0U;
	int64_t deadline;
	int rc;

	rc = harness_prepare();
	zassert_equal(rc, 0, "the harness preparation failed: %d", rc);

	rc = sirena_lwm2m_transport_start();
	zassert_equal(rc, 0, "the transport failed: %d", rc);

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_CONFORMANCE_BOOTSTRAP)
	{
		struct sirena_lwm2m_bootstrap_result result;
		char uri[128];
		size_t length = sizeof(uri);
		bool bootstrap = false;

		printk("sirena lwm2m conformance harness: bootstrapping with %s as %s\n",
		       CONFIG_SIRENA_LWM2M_CONFORMANCE_BOOTSTRAP_URI,
		       CONFIG_SIRENA_LWM2M_CONFORMANCE_ENDPOINT_NAME);

		rc = sirena_lwm2m_bootstrap(&result);
		zassert_equal(rc, 0, "the bootstrap failed: %d", rc);
		zassert_equal(result.security_instance, 0U, "unexpected security instance");
		zassert_equal(result.server_instance, 0U, "unexpected server instance");

		printk("sirena lwm2m conformance harness: bootstrapped\n");

		rc = sirena_lwm2m_get_boolean(HARNESS_SECURITY_OBJECT_ID, 1U,
					      HARNESS_SECURITY_BOOTSTRAP_RESOURCE, &bootstrap);
		zassert_equal(rc, 0, "the bootstrap account read failed: %d", rc);
		zassert_true(bootstrap, "the bootstrap account did not survive the bootstrap delete");

		printk("sirena lwm2m conformance harness: the bootstrap account survived the delete\n");

		rc = sirena_lwm2m_get_string(HARNESS_SECURITY_OBJECT_ID, result.security_instance,
					     HARNESS_SECURITY_URI_RESOURCE, uri, &length);
		zassert_equal(rc, 0, "the received account read failed: %d", rc);
		zassert_true(strcmp(uri, CONFIG_SIRENA_LWM2M_CONFORMANCE_SERVER_URI) == 0,
			     "the received account carries the uri %s", uri);

		printk("sirena lwm2m conformance harness: the received account carries the uri of the "
		       "server\n");

		zassert_equal(sirena_lwm2m_objects_active_security_instance(), result.security_instance,
			      "the registration does not use the received security instance");
		zassert_equal(sirena_lwm2m_objects_active_server_instance(), result.server_instance,
			      "the registration does not use the received server instance");

		printk("sirena lwm2m conformance harness: the registration uses the received account\n");

		rc = sirena_lwm2m_erase_account(1U);
		zassert_equal(rc, 0, "the erase of the bootstrap account failed: %d", rc);

		printk("sirena lwm2m conformance harness: erased the bootstrap account\n");
	}
#endif

	printk("sirena lwm2m conformance harness: registering with %s as %s\n",
	       CONFIG_SIRENA_LWM2M_CONFORMANCE_SERVER_URI, CONFIG_SIRENA_LWM2M_CONFORMANCE_ENDPOINT_NAME);

	rc = harness_register();
	zassert_equal(rc, 0, "the registration with the server failed: %d", rc);

	printk("sirena lwm2m conformance harness: registered\n");

	deadline = k_uptime_get() + CONFIG_SIRENA_LWM2M_CONFORMANCE_COMMAND_TIMEOUT_MS;

	while (k_uptime_get() < deadline) {
		(void)harness_publish_telemetry();

		if (harness_notification_count() > 0U && harness_write_applied() &&
		    harness_command_seen(&object_id, &instance_id, &resource_id) &&
		    harness_firmware_transferred()) {
			break;
		}

		k_sleep(K_MSEC(CONFIG_SIRENA_LWM2M_CONFORMANCE_TELEMETRY_INTERVAL_MS));
	}

	zassert_true(harness_notification_count() > 0U,
		     "the server did not receive a telemetry notification");
	zassert_true(harness_write_applied(),
		     "the server did not write the UTC offset resource of the client");
	zassert_true(harness_command_seen(&object_id, &instance_id, &resource_id),
		     "the server did not execute a command on the client");
	zassert_equal(object_id, HARNESS_OBJECT_ID, "the command carries an unexpected object");
	zassert_equal(instance_id, HARNESS_INSTANCE_ID, "the command carries an unexpected instance");
	zassert_equal(resource_id, HARNESS_REBOOT_RESOURCE_ID,
		      "the command carries an unexpected resource");

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
	zassert_true(harness_firmware_transferred(),
		     "the client did not receive the whole firmware package in more than one chunk");
	zassert_equal(harness_firmware_bytes_received(),
		      CONFIG_SIRENA_LWM2M_CONFORMANCE_FIRMWARE_PACKAGE_SIZE,
		      "the client received another number of bytes than the server wrote");
	zassert_equal(harness_firmware_failure_result(),
		      SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE,
		      "the firmware transfer failed");
#endif

	rc = sirena_lwm2m_transport_deregister();
	zassert_equal(rc, 0, "the deregistration failed: %d", rc);

	printk("sirena lwm2m conformance harness: deregistered\n");
}
