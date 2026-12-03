#include "sample_flow.h"
#include <sirena/lwm2m/object_registry.h>
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#include <sirena/lwm2m/firmware_update.h>
#endif
#if IS_ENABLED(CONFIG_SIRENA_LWM2M_BOOTSTRAP)
#include <sirena/lwm2m/bootstrap.h>
#endif
#include <sirena/lwm2m/objects.h>
#include <sirena/lwm2m/protocol.h>
#include <sirena/lwm2m/transport.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <errno.h>
#include <string.h>

#define SIRENA_LWM2M_SECURITY_OBJECT_ID 0U
#define SIRENA_LWM2M_SECURITY_URI_RESOURCE 0U

static K_MUTEX_DEFINE(sample_lock);
static struct sirena_lwm2m_sample_state sample_state;
static bool sample_reset_pending;

static void sample_state_error(int error)
{
	k_mutex_lock(&sample_lock, K_FOREVER);
	sample_state.last_error = error;
	k_mutex_unlock(&sample_lock);
}

static void sample_state_bootstrap(uint16_t security_instance, uint16_t server_instance,
                                  size_t skipped)
{
    k_mutex_lock(&sample_lock, K_FOREVER);
    sample_state.bootstrapped = true;
    sample_state.bootstrap_security_instance = security_instance;
    sample_state.bootstrap_server_instance = server_instance;
    sample_state.bootstrap_skipped = skipped;
    k_mutex_unlock(&sample_lock);
}

static void sample_state_registered(void)
{
	k_mutex_lock(&sample_lock, K_FOREVER);
	sample_state.registered = true;
	k_mutex_unlock(&sample_lock);
}

static void sample_state_telemetry(int64_t value, uint32_t observers)
{
	k_mutex_lock(&sample_lock, K_FOREVER);
	sample_state.telemetry_reports++;
	sample_state.notifications_sent += observers;
	sample_state.last_telemetry_value = value;
	k_mutex_unlock(&sample_lock);
}

static void sample_execute_handler(uint16_t object_id, uint16_t instance_id,
                                   uint16_t resource_id, void *user_data)
{
	(void)user_data;

	k_mutex_lock(&sample_lock, K_FOREVER);
	sample_state.command_handled = true;
	sample_state.command_object_id = object_id;
	sample_state.command_instance_id = instance_id;
	sample_state.command_resource_id = resource_id;
	if (object_id == SIRENA_LWM2M_SAMPLE_DEVICE_OBJECT_ID &&
	    instance_id == SIRENA_LWM2M_SAMPLE_INSTANCE_ID &&
	    resource_id == SIRENA_LWM2M_SAMPLE_REBOOT_RESOURCE_ID) {
		sample_reset_pending = true;
	}
	k_mutex_unlock(&sample_lock);

	printk("sirena lwm2m sample: command %u/%u/%u received\n", object_id, instance_id,
	       resource_id);
}

static bool sample_reset_take(void)
{
	bool reset;

	k_mutex_lock(&sample_lock, K_FOREVER);
	reset = sample_reset_pending;
	sample_reset_pending = false;
	k_mutex_unlock(&sample_lock);

	return reset;
}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
#define SIRENA_LWM2M_SAMPLE_PACKAGE_VERSION "2.0.0"

static uint8_t sample_firmware_package[CONFIG_SIRENA_LWM2M_SAMPLE_FIRMWARE_PACKAGE_SIZE];
static size_t sample_firmware_total;
static size_t sample_firmware_received;
static size_t sample_firmware_kept;
static size_t sample_firmware_received_checksum;
static size_t sample_firmware_kept_checksum;

static void sample_firmware_begin(size_t total_size, void *user_data)
{
	(void)user_data;

	sample_firmware_total = total_size;
	sample_firmware_received = 0U;
	sample_firmware_kept = 0U;
	sample_firmware_received_checksum = 0U;
	sample_firmware_kept_checksum = 0U;
	memset(sample_firmware_package, 0, sizeof(sample_firmware_package));

	printk("sirena lwm2m sample: firmware update transfer beginning: %u bytes\n",
	       (unsigned)total_size);
}

static void sample_firmware_chunk(const void *data, size_t length, void *user_data)
{
	const uint8_t *bytes = data;

	(void)user_data;

	for (size_t i = 0; i < length; ++i) {
		sample_firmware_received_checksum += bytes[i];
	}

	if (sample_firmware_kept + length <= sizeof(sample_firmware_package)) {
		memcpy(&sample_firmware_package[sample_firmware_kept], data, length);

		for (size_t i = 0; i < length; ++i) {
			sample_firmware_kept_checksum += bytes[i];
		}

		sample_firmware_kept += length;
	}

	sample_firmware_received += length;

	printk("sirena lwm2m sample: firmware update chunk received: %u bytes\n",
	       (unsigned)length);
}

static void sample_firmware_complete(void *user_data)
{
	(void)user_data;

	printk("sirena lwm2m sample: firmware package received: %u bytes, checksum %u\n",
	       (unsigned)sample_firmware_received, (unsigned)sample_firmware_received_checksum);
}

static bool sample_firmware_install(const char *name, const char *version, void *user_data)
{
	enum sirena_lwm2m_firmware_update_result result;

	(void)user_data;

	printk("sirena lwm2m sample: firmware update installation requested: %s %s\n",
	       name != NULL ? name : "", version != NULL ? version : "");

	if (sample_firmware_kept != sample_firmware_received) {
		printk("sirena lwm2m sample: firmware package validated: too large\n");
		result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NOT_ENOUGH_SPACE;
	} else if (sample_firmware_total > 0U &&
		   sample_firmware_received != sample_firmware_total) {
		printk("sirena lwm2m sample: firmware package validated: incomplete\n");
		result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE;
	} else if (sample_firmware_kept_checksum != sample_firmware_received_checksum) {
		printk("sirena lwm2m sample: firmware package validated: corrupt\n");
		result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_INVALID_PACKAGE;
	} else {
		printk("sirena lwm2m sample: firmware package validated: ok\n");
		result = SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
	}

	(void)sirena_lwm2m_firmware_update_report_result(result);
	printk("sirena lwm2m sample: firmware update reported result %d\n", (int)result);

	return result == SIRENA_LWM2M_FIRMWARE_UPDATE_RESULT_NONE;
}

static void sample_firmware_fail(enum sirena_lwm2m_firmware_update_result result,
				 void *user_data)
{
	(void)user_data;

	printk("sirena lwm2m sample: firmware update failed: %d\n", (int)result);
}

static struct sirena_lwm2m_firmware_update_callbacks sample_firmware_callbacks = {
	.begin = sample_firmware_begin,
	.chunk = sample_firmware_chunk,
	.complete = sample_firmware_complete,
	.install = sample_firmware_install,
	.fail = sample_firmware_fail,
};
#endif

static int sample_set_device_string(uint16_t resource_id, const char *value)
{
	if (value == NULL) {
		return 0;
	}

	return sirena_lwm2m_set_string(SIRENA_LWM2M_SAMPLE_DEVICE_OBJECT_ID,
				       SIRENA_LWM2M_SAMPLE_INSTANCE_ID, resource_id, value);
}

static int sample_prepare(const struct sirena_lwm2m_sample_config *config)
{
	struct sirena_lwm2m_provisioning provisioning = {
		.server_uri = config->server_uri,
		.security_mode = config->security_mode,
		.identity = config->identity,
		.identity_length = config->identity_length,
		.secret_key = config->secret_key,
		.secret_key_length = config->secret_key_length,
		.short_server_id = config->short_server_id,
		.lifetime = config->lifetime,
		.binding = config->binding,
	};
	struct sirena_lwm2m_resource *resource;
	int rc;

	rc = sirena_lwm2m_registry_init();
	if (rc != 0) {
		printk("sirena lwm2m sample: the registry failed: %d\n", rc);
		return rc;
	}

	rc = sirena_lwm2m_objects_init();
	if (rc != 0) {
		printk("sirena lwm2m sample: the objects failed: %d\n", rc);
		return rc;
	}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_SAMPLE_BOOTSTRAP)
	rc = sirena_lwm2m_provision_instance(&provisioning, 0U, true);
#else
	rc = sirena_lwm2m_provision(&provisioning);
#endif
	if (rc != 0) {
		printk("sirena lwm2m sample: the provisioning failed: %d\n", rc);
		return rc;
	}

	rc = sample_set_device_string(SIRENA_LWM2M_SAMPLE_MANUFACTURER_RESOURCE_ID,
				       config->manufacturer);
	if (rc != 0) {
		printk("sirena lwm2m sample: the manufacturer failed: %d\n", rc);
		return rc;
	}

	rc = sample_set_device_string(SIRENA_LWM2M_SAMPLE_MODEL_RESOURCE_ID,
				       config->model_number);
	if (rc != 0) {
		printk("sirena lwm2m sample: the model number failed: %d\n", rc);
		return rc;
	}

	rc = sample_set_device_string(SIRENA_LWM2M_SAMPLE_SERIAL_RESOURCE_ID,
				       config->serial_number);
	if (rc != 0) {
		printk("sirena lwm2m sample: the serial number failed: %d\n", rc);
		return rc;
	}

	rc = sample_set_device_string(SIRENA_LWM2M_SAMPLE_FIRMWARE_RESOURCE_ID,
				       config->firmware_version);
	if (rc != 0) {
		printk("sirena lwm2m sample: the firmware version failed: %d\n", rc);
		return rc;
	}

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_OBJECT_FIRMWARE_UPDATE_OPTIONAL)
	rc = sirena_lwm2m_firmware_update_register(&sample_firmware_callbacks, NULL);
	if (rc != 0) {
		printk("sirena lwm2m sample: the firmware update callbacks failed: %d\n", rc);
		return rc;
	}

	rc = sirena_lwm2m_firmware_update_set_package_info("sirena-sample",
							    SIRENA_LWM2M_SAMPLE_PACKAGE_VERSION);
	if (rc != 0) {
		printk("sirena lwm2m sample: the firmware package info failed: %d\n", rc);
		return rc;
	}
#endif

	rc = sirena_lwm2m_find_resource(SIRENA_LWM2M_SAMPLE_DEVICE_OBJECT_ID,
					SIRENA_LWM2M_SAMPLE_INSTANCE_ID,
					SIRENA_LWM2M_SAMPLE_BATTERY_RESOURCE_ID, &resource);
	if (rc != 0) {
		printk("sirena lwm2m sample: the telemetry resource %u is not registered\n",
		       SIRENA_LWM2M_SAMPLE_BATTERY_RESOURCE_ID);
		return -ENOTSUP;
	}

	rc = sirena_lwm2m_set_execute_handler(sample_execute_handler, NULL);
	if (rc != 0) {
		printk("sirena lwm2m sample: the execute handler failed: %d\n", rc);
		return rc;
	}

	rc = sirena_lwm2m_transport_set_endpoint_name(config->endpoint_name);
	if (rc != 0) {
		printk("sirena lwm2m sample: the endpoint name failed: %d\n", rc);
		return rc;
	}

	return 0;
}

static void sample_run_telemetry(const struct sirena_lwm2m_sample_config *config)
{
	int64_t deadline = k_uptime_get() + (int64_t)config->run_seconds * 1000;
	int64_t value = SIRENA_LWM2M_SAMPLE_BATTERY_START;

	while (k_uptime_get() < deadline) {
		struct sirena_lwm2m_value telemetry_value = {
			.type = SIRENA_LWM2M_VALUE_INTEGER,
		};
		int rc;

		k_sleep(K_MSEC(config->telemetry_interval_ms));

		if (sample_reset_take()) {
			value = SIRENA_LWM2M_SAMPLE_BATTERY_START;
		} else if (value > 0) {
			value -= SIRENA_LWM2M_SAMPLE_BATTERY_STEP;
		}

		telemetry_value.data.integer = value;

		rc = sirena_lwm2m_set_value(SIRENA_LWM2M_SAMPLE_DEVICE_OBJECT_ID,
					    SIRENA_LWM2M_SAMPLE_INSTANCE_ID,
					    SIRENA_LWM2M_SAMPLE_BATTERY_RESOURCE_ID,
					    &telemetry_value);
		if (rc != 0) {
			printk("sirena lwm2m sample: the telemetry value failed: %d\n", rc);
			continue;
		}

		rc = sirena_lwm2m_notify_resource(SIRENA_LWM2M_SAMPLE_DEVICE_OBJECT_ID,
						  SIRENA_LWM2M_SAMPLE_INSTANCE_ID,
						  SIRENA_LWM2M_SAMPLE_BATTERY_RESOURCE_ID);
		if (rc < 0) {
			printk("sirena lwm2m sample: the notification failed: %d\n", rc);
			continue;
		}

		sample_state_telemetry(value, (uint32_t)rc);

		printk("sirena lwm2m sample: telemetry %lld published to %d observers\n",
		       (long long)value, rc);
	}
}

void sirena_lwm2m_sample_config_from_kconfig(struct sirena_lwm2m_sample_config *config)
{
	if (config == NULL) {
		return;
	}

	memset(config, 0, sizeof(*config));

	config->server_uri = CONFIG_SIRENA_LWM2M_SAMPLE_SERVER_URI;
	config->endpoint_name = CONFIG_SIRENA_LWM2M_SAMPLE_ENDPOINT_NAME;
	config->security_mode = (uint8_t)CONFIG_SIRENA_LWM2M_SAMPLE_SECURITY_MODE;
	config->identity = CONFIG_SIRENA_LWM2M_SAMPLE_IDENTITY;
	config->identity_length = sizeof(CONFIG_SIRENA_LWM2M_SAMPLE_IDENTITY) - 1U;
	config->secret_key = CONFIG_SIRENA_LWM2M_SAMPLE_SECRET_KEY;
	config->secret_key_length = sizeof(CONFIG_SIRENA_LWM2M_SAMPLE_SECRET_KEY) - 1U;
	config->short_server_id = (uint16_t)CONFIG_SIRENA_LWM2M_SAMPLE_SHORT_SERVER_ID;
	config->lifetime = (uint32_t)CONFIG_SIRENA_LWM2M_SAMPLE_LIFETIME;
	config->binding = CONFIG_SIRENA_LWM2M_SAMPLE_BINDING;
	config->manufacturer = CONFIG_SIRENA_LWM2M_SAMPLE_MANUFACTURER;
	config->model_number = CONFIG_SIRENA_LWM2M_SAMPLE_MODEL_NUMBER;
	config->serial_number = CONFIG_SIRENA_LWM2M_SAMPLE_SERIAL_NUMBER;
	config->firmware_version = CONFIG_SIRENA_LWM2M_SAMPLE_FIRMWARE_VERSION;
	config->run_seconds = (uint32_t)CONFIG_SIRENA_LWM2M_SAMPLE_RUN_SECONDS;
	config->telemetry_interval_ms = (uint32_t)CONFIG_SIRENA_LWM2M_SAMPLE_TELEMETRY_INTERVAL_MS;
}

int sirena_lwm2m_sample_state_read(struct sirena_lwm2m_sample_state *state)
{
	if (state == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&sample_lock, K_FOREVER);
	*state = sample_state;
	k_mutex_unlock(&sample_lock);

	return 0;
}

int sirena_lwm2m_sample_run(const struct sirena_lwm2m_sample_config *config)
{
	int rc;

	if (config == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&sample_lock, K_FOREVER);
	memset(&sample_state, 0, sizeof(sample_state));
	sample_reset_pending = false;
	k_mutex_unlock(&sample_lock);

	rc = sample_prepare(config);
	if (rc != 0) {
		sample_state_error(rc);
		return rc;
	}

	printk("sirena lwm2m sample: registering with %s as %s\n", config->server_uri,
	       config->endpoint_name);

#if IS_ENABLED(CONFIG_SIRENA_LWM2M_SAMPLE_BOOTSTRAP)
	{
		struct sirena_lwm2m_bootstrap_result result;
		char uri[CONFIG_SIRENA_LWM2M_SERVER_URI_MAX + 1U];
		size_t uri_length = sizeof(uri);

		rc = sirena_lwm2m_transport_start();
		if (rc != 0) {
			printk("sirena lwm2m sample: the transport failed: %d\n", rc);
			sample_state_error(rc);
			return rc;
		}

		rc = sirena_lwm2m_bootstrap(&result);
		if (rc != 0) {
			printk("sirena lwm2m sample: the bootstrap failed: %d\n", rc);
			sample_state_error(rc);
			return rc;
		}

		sample_state_bootstrap(result.security_instance, result.server_instance,
		                       result.skipped);
		sample_state_registered();

		rc = sirena_lwm2m_get_string(SIRENA_LWM2M_SECURITY_OBJECT_ID,
		                              result.security_instance,
		                              SIRENA_LWM2M_SECURITY_URI_RESOURCE, uri, &uri_length);
		if (rc != 0) {
			printk("sirena lwm2m sample: the bootstrapped account could not be read: %d\n", rc);
		} else {
			printk("sirena lwm2m sample: the bootstrapped account is %s\n", uri);
		}

		printk("sirena lwm2m sample: bootstrapped security instance %u server instance %u "
		       "skipped %zu\n",
		       result.security_instance, result.server_instance, result.skipped);
	}
#endif

	rc = sirena_lwm2m_transport_start();
	if (rc != 0) {
		printk("sirena lwm2m sample: the transport failed: %d\n", rc);
		sample_state_error(rc);
		return rc;
	}

#if !IS_ENABLED(CONFIG_SIRENA_LWM2M_SAMPLE_BOOTSTRAP)
	rc = sirena_lwm2m_transport_register();
	if (rc != 0) {
		printk("sirena lwm2m sample: the registration failed: %d\n", rc);
		sample_state_error(rc);
	} else {
		sample_state_registered();
		printk("sirena lwm2m sample: registered\n");
	}
#else
	printk("sirena lwm2m sample: registered with the account the bootstrap produced\n");
#endif

	sample_run_telemetry(config);

	rc = sirena_lwm2m_transport_deregister();
	if (rc != 0) {
		printk("sirena lwm2m sample: the deregistration failed: %d\n", rc);
		sample_state_error(rc);
	} else {
		printk("sirena lwm2m sample: deregistered\n");
	}

	return 0;
}
