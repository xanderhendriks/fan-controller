$.ajaxSetup({
    cache: false
});

var fan_count = 0;

function open_tab(evt, tabName) {
    var i, tabcontent, tablinks;
    tabcontent = document.getElementsByClassName("tabcontent");
    for (i = 0; i < tabcontent.length; i++) {
        tabcontent[i].style.display = "none";
    }
    tablinks = document.getElementsByClassName("tablinks");
    for (i = 0; i < tablinks.length; i++) {
        tablinks[i].className = tablinks[i].className.replace(" active", "");
    }
    document.getElementById(tabName).style.display = "block";
    evt.currentTarget.className += " active";
}

function rest_call(uri, callback, complete_callback) {
    $.ajax({
        url: uri,
        success: callback,
        complete: complete_callback,
        error: function (xhr, error_status, error_thrown) {
            console.log(error_status);
        }
    });
}

function ensure_fan_rows(count) {
    if (count === fan_count) {
        return;
    }
    fan_count = count;

    var $table = $("#fan_table");
    $table.find("tr.fan-row").remove();

    for (var i = 1; i <= count; i++) {
        $table.append('<tr class="fan-row">' +
            '<td>Fan ' + i + '</td>' +
            '<td><span id="fan_rpm_' + i + '" class="value">-</span></td>' +
            '</tr>');
    }
}

function render_temperature(selector, celsius, missing_text) {
    if (celsius === null || celsius === undefined) {
        $(selector).text(missing_text);
    } else {
        $(selector).text(celsius.toFixed(1) + " °C");
    }
}

function render_status(data) {
    if (!data) {
        return;
    }

    $("#status_mode").text(data.mode === "manual" ? "Manual" : "Auto");

    render_temperature("#status_cabinet", data.cabinet_c, "no reading (failsafe)");
    render_temperature("#status_intake", data.intake_c, "no reading");

    // All fans share one PWM output, so there is a single duty cycle to show.
    // Leave the slider alone while the user is dragging it.
    if (data.pwm !== null && data.pwm !== undefined) {
        var $slider = $("#pwm_slider");
        if (!$slider.is(":focus") && !$slider.is(":active")) {
            $slider.val(data.pwm);
            $("#pwm_slider_value").text(data.pwm + "%");
        }
    }

    render_supply_status(data);

    if (!data.fans) {
        return;
    }

    ensure_fan_rows(data.fans.length);

    for (var i = 0; i < data.fans.length; i++) {
        var fan = data.fans[i];
        $("#fan_rpm_" + fan.id).text(fan.rpm === null ? "n/a" : fan.rpm + " RPM");
    }
}

function format_volts(volts) {
    if (volts === null || volts === undefined) {
        return "not measured";
    }
    return volts.toFixed(2) + " V";
}

// The fan PWM is only written while the +12V rail is inside the configured
// window, so show the rail next to whether the PWM is released or held.
function render_supply_status(data) {
    if (data.supply_ok === undefined) {
        return;
    }

    $("#status_supply").text(format_volts(data.supply_v));

    var $state = $("#status_supply_state");
    $state.removeClass("released held");
    if (data.supply_ok) {
        $state.text("PWM released").addClass("released");
    } else {
        $state.text("PWM held").addClass("held");
    }
}

function init_pwm_slider() {
    $("#pwm_slider").on("input change", function () {
        $("#pwm_slider_value").text(this.value + "%");
    });
    $("#pwm_slider").on("change", function () {
        set_fan_pwm(parseInt(this.value, 10));
    });
}

function load_status() {
    rest_call('/status/get', render_status);
}

var ws = null;
var ws_reconnect_timer = null;

function start_ws() {
    if (ws_reconnect_timer) {
        clearTimeout(ws_reconnect_timer);
        ws_reconnect_timer = null;
    }
    var protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
    var url = protocol + "//" + window.location.host + "/ws";
    ws = new WebSocket(url);

    ws.onopen = function () {
        console.log("WebSocket connected");
    };

    ws.onmessage = function (event) {
        try {
            render_status(JSON.parse(event.data));
        } catch (e) {
            console.error("WebSocket message parse error:", e);
        }
    };

    ws.onclose = function () {
        console.log("WebSocket closed, reconnecting in 2s...");
        ws_reconnect_timer = setTimeout(start_ws, 2000);
    };

    ws.onerror = function (err) {
        console.error("WebSocket error", err);
    };
}

function set_fan_pwm(percent) {
    $.ajax({
        url: '/fan/set',
        type: 'POST',
        contentType: 'application/json',
        data: JSON.stringify({ pwm: percent }),
        success: function () {
            load_status();
        },
        error: function () {
            $("#config_status_message").text("Failed to set fan speed").css("color", "red");
        }
    });
}

function set_mode(mode) {
    $.ajax({
        url: '/fan/set',
        type: 'POST',
        contentType: 'application/json',
        data: JSON.stringify({ mode: mode }),
        success: function () {
            load_status();
        },
        error: function () {
            $("#config_status_message").text("Failed to set control mode").css("color", "red");
        }
    });
}

function load_info() {
    rest_call('/info/get', function (data) {
        $("#info_hostname").text(data.hostname || "");
        $("#info_ip").text(data.ip_address || "");
        $("#info_mac").text(data.mac_address || "");
        $("#info_app_version").text(data.app_version || "");
        $("#info_compile_time").text(data.compile_time || "");
        $("#info_idf_version").text(data.idf_version || "");
        $("#info_mcu").text(data.mcu || "");
        $("#info_flash").text(data.flash || "");
        $("#info_heap").text(data.min_heap || "");
        $("#info_fan_count").text(data.fan_count != null ? data.fan_count : "");
        $("#info_ota_state").text(data.ota_state === "trial" ? "on trial (confirming shortly)" : (data.ota_state || ""));
    });
}

function upload_firmware(progress_callback, success_callback) {
    var url = "/update";
    var file = $("#firmware_upgrade_input")[0].files[0];

    if (!file) {
        alert("Select a .bin file first.");
        return;
    }

    if (!file.name.endsWith(".bin")) {
        alert("Filename not allowed.");
        return;
    }

    $("#firmware_upgrade_panel_form").hide();

    $.ajax({
        url: url,
        data: file,
        cache: false,
        contentType: "application/octet-stream",
        processData: false,
        type: "POST",
        xhr: function () {
            var xhr = $.ajaxSettings.xhr();
            if (xhr.upload) {
                xhr.upload.addEventListener('progress', progress_callback, false);
            }
            return xhr;
        },
        success: function (data) {
            console.log(data);
            success_callback(data);
        },
        error: function () {
            $("#firmware_upgrade_panel_progress").html("<h2>Failed</h2>");
            $("#firmware_upgrade_panel_form").show();
        }
    });
}

function upload_firmware_progress(event_data) {
    if (event_data.lengthComputable) {
        var max = event_data.total;
        var current = event_data.loaded;

        var percentage = Math.round((current * 100) / max);
        console.log(percentage);

        if (percentage >= 99) {
            percentage = 99;
        }

        $("#firmware_upgrade_panel_progress").html("<h2>" + percentage + "%</h2>");
    }
}

function upgrade_firmware_success(data) {
    $("#firmware_upgrade_panel_progress").html("<h2>Success</h2>Reboot required<br/>The controller is being restarted...");
    setTimeout(function () {
        console.log('Restarting client')
        window.location.href = '/';
    }, 2000);
}

function load_config_handler() {
    rest_call('/config/get', function (data) {
        if (data) {
            $("#config_mqtt_server").val(data.mqtt_server || "");
            $("#config_mqtt_port").val(data.mqtt_port != null ? data.mqtt_port : "");
            $("#config_mqtt_topic").val(data.mqtt_topic || "");
            $("#config_mqtt_cabinet_topic").val(data.mqtt_cabinet_topic || "");
            $("#config_mqtt_intake_topic").val(data.mqtt_intake_topic || "");
            $("#config_fan_mode").val(data.fan_mode || "auto");
            $("#config_manual_duty").val(data.manual_duty != null ? data.manual_duty : "");
            $("#config_min_duty").val(data.min_duty != null ? data.min_duty : "");
            $("#config_failsafe_duty").val(data.failsafe_duty != null ? data.failsafe_duty : "");
            $("#config_temp_min_c").val(data.temp_min_c != null ? data.temp_min_c : "");
            $("#config_temp_max_c").val(data.temp_max_c != null ? data.temp_max_c : "");
            $("#config_min_delta_c").val(data.min_delta_c != null ? data.min_delta_c : "");
            $("#config_temp_timeout_s").val(data.temp_timeout_s != null ? data.temp_timeout_s : "");
            $("#config_publish_s").val(data.publish_s != null ? data.publish_s : "");
            $("#config_supply_min_v").val(data.supply_min_mv != null ? (data.supply_min_mv / 1000).toFixed(1) : "");
            $("#config_supply_max_v").val(data.supply_max_mv != null ? (data.supply_max_mv / 1000).toFixed(1) : "");
            $("#config_status_message").text("Configuration loaded").css("color", "green");
            setTimeout(function () {
                $("#config_status_message").text("");
            }, 3000);
        }
    });
}

function save_config_handler() {
    var config_data = {
        mqtt_server: $("#config_mqtt_server").val(),
        mqtt_port: parseInt($("#config_mqtt_port").val(), 10) || 1883,
        mqtt_topic: $("#config_mqtt_topic").val(),
        mqtt_cabinet_topic: $("#config_mqtt_cabinet_topic").val(),
        mqtt_intake_topic: $("#config_mqtt_intake_topic").val(),
        fan_mode: $("#config_fan_mode").val(),
        manual_duty: parseInt($("#config_manual_duty").val(), 10),
        min_duty: parseInt($("#config_min_duty").val(), 10),
        failsafe_duty: parseInt($("#config_failsafe_duty").val(), 10),
        temp_min_c: parseFloat($("#config_temp_min_c").val()),
        temp_max_c: parseFloat($("#config_temp_max_c").val()),
        min_delta_c: parseFloat($("#config_min_delta_c").val()),
        temp_timeout_s: parseInt($("#config_temp_timeout_s").val(), 10),
        publish_s: parseInt($("#config_publish_s").val(), 10),
        supply_min_mv: Math.round(parseFloat($("#config_supply_min_v").val()) * 1000),
        supply_max_mv: Math.round(parseFloat($("#config_supply_max_v").val()) * 1000)
    };

    // An empty window would hold the fans forever, the device rejects it too
    if (!(config_data.supply_min_mv < config_data.supply_max_mv)) {
        $("#config_status_message").text("The minimum +12V rail must be below the maximum").css("color", "red");
        return;
    }

    $.ajax({
        url: '/config/set',
        type: 'POST',
        contentType: 'application/json',
        data: JSON.stringify(config_data),
        success: function (response) {
            $("#config_status_message").text("Configuration saved successfully").css("color", "green");
            load_status();
            setTimeout(function () {
                $("#config_status_message").text("");
            }, 3000);
        },
        error: function (xhr, status, error) {
            $("#config_status_message").text("Failed to save configuration").css("color", "red");
        }
    });
}

function fetch_logs() {
    var $out = $('#log_output');
    $out.text('Fetching...');
    $.ajax({
        url: '/logs/get',
        cache: false,
        success: function (data) {
            $out.text(data);
            // Auto-scroll to bottom
            $out.scrollTop($out[0].scrollHeight);
        },
        error: function (xhr, status, err) {
            $out.text('Failed to fetch logs: ' + err);
        }
    });
}

function clear_logs_display() {
    $('#log_output').text('');
}

function reboot_device() {
    $.ajax({
        url: '/reboot',
        type: 'POST',
        success: function () {
            $("#config_status_message").text("Rebooting device...").css("color", "green");
            setTimeout(function () {
                window.location.href = '/';
            }, 3000);
        },
        error: function () {
            $("#config_status_message").text("Failed to reboot device").css("color", "red");
        }
    });
}

if (typeof window !== "undefined") {
    window.open_tab = open_tab;
    window.rest_call = rest_call;
    window.start_ws = start_ws;
    window.load_status = load_status;
    window.set_fan_pwm = set_fan_pwm;
    window.init_pwm_slider = init_pwm_slider;
    window.set_mode = set_mode;
    window.load_info = load_info;
    window.upload_firmware = upload_firmware;
    window.upload_firmware_progress = upload_firmware_progress;
    window.upgrade_firmware_success = upgrade_firmware_success;
    window.load_config_handler = load_config_handler;
    window.save_config_handler = save_config_handler;
    window.reboot_device = reboot_device;
    window.fetch_logs = fetch_logs;
    window.clear_logs_display = clear_logs_display;
}
