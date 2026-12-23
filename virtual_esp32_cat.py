"""
Simulator Virtual ESP32 + Kucing Virtual untuk Smart Pet Care IoT
----------------------------------------------------------------
Meniru perilaku:
1. Load Cell di bawah mangkuk (berat berkurang saat "kucing" makan)
2. 2x Float Switch + Pompa Air otomatis (air berkurang lalu terisi)
3. Sensor DHT22 (suhu & kelembapan ruangan kucing)
4. Event AI Kamera (deteksi kucing di area makan/minum)
5. Heartbeat status/koneksi (online=1) + LWT (online=0 saat putus)
6. Menerima perintah 2 arah (FEED_NOW / UPDATE_SCHEDULE) dari Mosquitto/Node-RED
"""

import json
import random
import time
import sys

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Library paho-mqtt belum terpasang. Jalankan: pip install paho-mqtt")
    sys.exit(1)

BROKER_HOST = "127.0.0.1"
BROKER_PORT = 1883
DEVICE_ID = "unit01"

TOPIC_PAKAN = f"smartpetcare/{DEVICE_ID}/sensor/pakan"
TOPIC_AIR = f"smartpetcare/{DEVICE_ID}/sensor/air"
TOPIC_LINGK = f"smartpetcare/{DEVICE_ID}/sensor/lingkungan"
TOPIC_AKTUATOR = f"smartpetcare/{DEVICE_ID}/status/aktuator"
TOPIC_KONTROL = f"smartpetcare/{DEVICE_ID}/kontrol/pakan"
TOPIC_AI = f"smartpetcare/{DEVICE_ID}/ai/notifikasi"
TOPIC_KONEKSI = f"smartpetcare/{DEVICE_ID}/status/koneksi"

state = {
    "weight_grams": 50.0,
    "water_pct": 70.0,
    "temp_c": 27.5,
    "hum_pct": 65.0,
    "cat_present": False,
    "visit_count": 0,
    "inactive_minutes": 0.0,
    "last_command_id": "",
}


def on_connect(client, userdata, flags, reason_code, properties=None):
    print(f"[MQTT] Terhubung ke broker {BROKER_HOST}:{BROKER_PORT}")
    client.publish(
        TOPIC_KONEKSI,
        json.dumps({"device_id": DEVICE_ID, "online": 1}),
        qos=1,
        retain=True,
    )
    client.subscribe(TOPIC_KONTROL, qos=1)


def on_message(client, userdata, msg):
    try:
        payload = json.loads(msg.payload.decode("utf-8"))
    except Exception:
        return

    cmd_id = str(payload.get("command_id", ""))
    if cmd_id and cmd_id == state["last_command_id"]:
        print(f"[EDGE] Perintah duplikat diabaikan (command_id={cmd_id})")
        return
    if cmd_id:
        state["last_command_id"] = cmd_id

    action = payload.get("action", "")
    if action == "FEED_NOW":
        portion = int(payload.get("portion", 1))
        if state["weight_grams"] >= 120.0:
            status = "SKIPPED_FULL"
            print(f"[EDGE] Mangkuk masih penuh ({state['weight_grams']:.1f}g), servo ditahan.")
        else:
            added = portion * 25.0
            state["weight_grams"] = min(200.0, state["weight_grams"] + added)
            status = "SUCCESS"
            print(f"[SERVO] Paddle wheel berputar {portion} porsi (+{added}g) -> Sisa: {state['weight_grams']:.1f}g")

        client.publish(
            TOPIC_AKTUATOR,
            json.dumps({
                "device_id": DEVICE_ID,
                "actuator": "servo",
                "trigger": "manual",
                "status": status,
                "command_id": cmd_id,
                "portion": portion,
            }),
            qos=1,
        )


def simulate_cat_and_environment(client):
    # Simulasi kucing datang ke area makan/minum
    if not state["cat_present"] and random.random() < 0.35:
        state["cat_present"] = True
        state["visit_count"] += 1
        state["inactive_minutes"] = 0.0
        print("[KUCING VIRTUAL] Kucing masuk ke area makan/minum (terdeteksi kamera AI)")
    elif state["cat_present"]:
        if state["weight_grams"] > 0:
            eaten = round(random.uniform(4.0, 9.0), 1)
            state["weight_grams"] = max(0.0, round(state["weight_grams"] - eaten, 1))
            print(f"[KUCING VIRTUAL] Kucing makan -{eaten}g (sisa di mangkuk: {state['weight_grams']}g)")
        if state["water_pct"] > 15:
            state["water_pct"] = max(10.0, round(state["water_pct"] - random.uniform(4.0, 8.0), 1))
        if random.random() < 0.35:
            state["cat_present"] = False
            print("[KUCING VIRTUAL] Kucing meninggalkan area makan/minum")
    else:
        state["inactive_minutes"] = round(state["inactive_minutes"] + 0.1, 1)

    # Logika otomatis Smart Water Dispenser (2x Float Switch)
    if state["water_pct"] <= 20.0:
        print("[POMPA AIR] Float switch MIN aktif -> Pompa mengisi air ke batas MAX...")
        state["water_pct"] = 95.0
        client.publish(
            TOPIC_AKTUATOR,
            json.dumps({
                "device_id": DEVICE_ID,
                "actuator": "pump",
                "trigger": "auto",
                "status": "SUCCESS",
                "command_id": "auto_water",
                "portion": 0,
            }),
            qos=1,
        )

    # Variasi suhu & kelembapan DHT22
    state["temp_c"] = round(max(24.0, min(32.0, state["temp_c"] + random.uniform(-0.3, 0.3))), 1)
    state["hum_pct"] = round(max(50.0, min(80.0, state["hum_pct"] + random.uniform(-0.8, 0.8))), 1)


def main():
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="Virtual_ESP32_PetCare")
    client.will_set(
        TOPIC_KONEKSI,
        json.dumps({"device_id": DEVICE_ID, "online": 0}),
        qos=1,
        retain=True,
    )
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(BROKER_HOST, BROKER_PORT, keepalive=15)
    client.loop_start()

    try:
        while True:
            simulate_cat_and_environment(client)

            # 0. Heartbeat koneksi berkala
            client.publish(
                TOPIC_KONEKSI,
                json.dumps({"device_id": DEVICE_ID, "online": 1}),
                qos=1,
                retain=True,
            )

            # 1. Publish sensor pakan
            client.publish(
                TOPIC_PAKAN,
                json.dumps({
                    "device_id": DEVICE_ID,
                    "weight_grams": state["weight_grams"],
                    "bowl_full": state["weight_grams"] >= 120.0,
                    "is_valid": True,
                }),
                qos=0,
            )

            # 2. Publish sensor air
            f_min = 1 if state["water_pct"] <= 20.0 else 0
            f_max = 1 if state["water_pct"] >= 90.0 else 0
            status_code = 2 if f_max else (0 if f_min else 1)
            client.publish(
                TOPIC_AIR,
                json.dumps({
                    "device_id": DEVICE_ID,
                    "float_min": f_min,
                    "float_max": f_max,
                    "status_code": status_code,
                }),
                qos=1,
            )

            # 3. Publish DHT22
            client.publish(
                TOPIC_LINGK,
                json.dumps({
                    "device_id": DEVICE_ID,
                    "temperature_c": state["temp_c"],
                    "humidity_pct": state["hum_pct"],
                }),
                qos=0,
            )

            # 4. Publish ringkasan AI
            client.publish(
                TOPIC_AI,
                json.dumps({
                    "device_id": DEVICE_ID,
                    "cat_detected": 1 if state["cat_present"] else 0,
                    "inactive_minutes": state["inactive_minutes"],
                    "visit_count": state["visit_count"],
                    "activity_level": "ACTIVE" if state["cat_present"] else "NOT_DETECTED",
                }),
                qos=1,
            )

            time.sleep(5)
    except KeyboardInterrupt:
        print("\n[SIMULATOR] Dihentikan.")
        client.publish(
            TOPIC_KONEKSI,
            json.dumps({"device_id": DEVICE_ID, "online": 0}),
            qos=1,
            retain=True,
        )
        client.loop_stop()
        client.disconnect()


if __name__ == "__main__":
    main()
