/**************************************************************************/
/*  test_ai_game_bridge.h                                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "../core/ai_ops_executor.h"
#include "../core/ai_tool_registry.h"
#include "../editor/ai_game_debugger_plugin.h"
#include "../editor/tools/ai_editor_tools.h"
#include "../editor/tools/ai_tool_context.h"
#include "../runtime/ai_game_bridge.h"
#include "../runtime/ai_runtime_variant.h"

#include "core/input/input.h"
#include "core/input/input_map.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/undo_redo.h"
#include "scene/3d/node_3d.h"
#include "scene/3d/physics/character_body_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "tests/test_macros.h"

namespace TestAIGameBridge {

// Receives bridge replies, router callbacks and executor results.
class GameProbe : public Object {
public:
	int replies = 0;
	Variant last_id;
	Dictionary last_reply;
	int done_calls = 0;
	Dictionary last_result;

	void on_bridge_reply(const Variant &p_id, const Dictionary &p_result) {
		replies++;
		last_id = p_id;
		last_reply = p_result;
	}
	void on_router_reply(const Dictionary &p_result) {
		replies++;
		last_reply = p_result;
	}
	void on_done(uint64_t p_id, const Dictionary &p_result) {
		done_calls++;
		last_result = p_result;
	}
};

// Records what the router sends; optionally forwards it to an in-process bridge (a game without a debugger).
class FakeGameTransport : public AIGameTransport {
public:
	struct Sent {
		int session = -1;
		String message;
		Array data;
	};
	int active_session = 0;
	Vector<Sent> sent;
	AIGameBridge *bridge = nullptr;

	virtual int get_active_session() const override { return active_session; }
	virtual void send(int p_session, const String &p_message, const Array &p_data) override {
		sent.push_back({ p_session, p_message, p_data });
		if (bridge) {
			bridge->handle_command(p_message.trim_prefix("ai:"), p_data[0], p_data[1]);
		}
	}
};

// Loops bridge replies back into the router, as the debugger does.
class Loopback : public Object {
public:
	AIGameRequestRouter *router = nullptr;
	void on_bridge_reply(const Variant &p_id, const Dictionary &p_result) {
		router->on_reply(0, p_id, p_result);
	}
};

// An Input Map action that exists for one test.
struct TestAction {
	StringName name;
	explicit TestAction(const StringName &p_name) :
			name(p_name) {
		InputMap::get_singleton()->add_action(name);
	}
	~TestAction() {
		InputMap::get_singleton()->erase_action(name);
	}
};

static Array _steps(const String &p_json) {
	return JSON::parse_string(p_json);
}

static Ref<InputEventAction> _action_event(const Vector<Ref<InputEvent>> &p_events, int p_index) {
	return p_index < p_events.size() ? Ref<InputEventAction>(p_events[p_index]) : Ref<InputEventAction>();
}

// AIGameInputPlayer

TEST_CASE("[AI][GameBridge][SceneTree] Input steps with an unknown type or action are rejected with the game's actions") {
	// Arrange
	TestAction action("ai_test_forward");
	AIGameInputPlayer player;

	// Act
	const String bad_type = player.parse(_steps(R"([{"type": "teleport"}])"));
	const String bad_action = player.parse(_steps(R"([{"type": "action", "action": "fly"}])"));
	const String empty = player.parse(Array());

	// Assert
	CHECK(bad_type.contains("unknown type 'teleport'"));
	CHECK(bad_action.contains("unknown input action 'fly'"));
	CHECK(bad_action.contains("ai_test_forward"));
	CHECK(empty.contains("empty"));
}

TEST_CASE("[AI][GameBridge][SceneTree] Action step presses on the first frame and releases after hold_ms") {
	// Arrange
	TestAction action("ai_test_forward");
	AIGameInputPlayer player;
	REQUIRE(player.parse(_steps(R"([{"type": "action", "action": "ai_test_forward", "hold_ms": 800, "strength": 0.5}])")).is_empty());
	Vector<Ref<InputEvent>> first, middle, last;

	// Act
	const bool done_first = player.tick(1000, Vector2(), first);
	const bool done_middle = player.tick(1500, Vector2(), middle);
	const bool done_last = player.tick(1800, Vector2(), last);

	// Assert
	CHECK_FALSE(done_first);
	REQUIRE(first.size() == 1);
	CHECK(_action_event(first, 0)->get_action() == StringName("ai_test_forward"));
	CHECK(_action_event(first, 0)->is_pressed());
	CHECK(_action_event(first, 0)->get_strength() == doctest::Approx(0.5));
	CHECK_FALSE(done_middle);
	CHECK(middle.is_empty());
	CHECK(done_last);
	REQUIRE(last.size() == 1);
	CHECK_FALSE(_action_event(last, 0)->is_pressed());
}

TEST_CASE("[AI][GameBridge] A zero-length press is released on the next frame, never in the same one") {
	// Arrange
	AIGameInputPlayer player;
	REQUIRE(player.parse(_steps(R"([{"type": "key", "key": "Space", "hold_ms": 0}, {"type": "key", "key": "Space", "hold_ms": 0}])")).is_empty());
	Vector<Ref<InputEvent>> frame1, frame2, frame3;

	// Act
	player.tick(100, Vector2(), frame1);
	player.tick(100, Vector2(), frame2);
	const bool done = player.tick(100, Vector2(), frame3);

	// Assert: press | release + press | release.
	REQUIRE(frame1.size() == 1);
	CHECK(frame1[0]->is_pressed());
	REQUIRE(frame2.size() == 2);
	CHECK_FALSE(frame2[0]->is_pressed());
	CHECK(frame2[1]->is_pressed());
	REQUIRE(frame3.size() == 1);
	CHECK_FALSE(frame3[0]->is_pressed());
	CHECK(done);
}

TEST_CASE("[AI][GameBridge] Key step with Shift+W sends keycode W with shift and an uppercase character") {
	// Arrange
	AIGameInputPlayer player;
	REQUIRE(player.parse(_steps(R"([{"type": "key", "key": "Shift+W"}])")).is_empty());
	Vector<Ref<InputEvent>> events;

	// Act
	player.tick(0, Vector2(), events);

	// Assert
	REQUIRE(events.size() == 1);
	const Ref<InputEventKey> key = events[0];
	REQUIRE(key.is_valid());
	CHECK(key->get_keycode() == Key::W);
	CHECK(key->get_physical_keycode() == Key::W);
	CHECK(key->is_shift_pressed());
	CHECK(key->get_unicode() == 'W');
}

TEST_CASE("[AI][GameBridge] Mouse motion spread over a duration adds up to the requested relative movement") {
	// Arrange
	AIGameInputPlayer player;
	REQUIRE(player.parse(_steps(R"([{"type": "mouse_motion", "relative": [300, -60], "duration_ms": 300}])")).is_empty());
	Vector<Ref<InputEvent>> events;
	bool done = false;

	// Act
	for (uint64_t t = 1000; t <= 1400 && !done; t += 50) {
		done = player.tick(t, Vector2(100, 100), events);
	}

	// Assert
	CHECK(done);
	CHECK(events.size() > 2);
	Vector2 total;
	for (const Ref<InputEvent> &ev : events) {
		const Ref<InputEventMouseMotion> mm = ev;
		REQUIRE(mm.is_valid());
		total += mm->get_relative();
	}
	CHECK(total.is_equal_approx(Vector2(300, -60)));
	const Ref<InputEventMouseMotion> last = events[events.size() - 1];
	CHECK(last->get_position().is_equal_approx(Vector2(400, 40)));
}

TEST_CASE("[AI][GameBridge][SceneTree] Inputs pressed with pressed:true stay held across steps and are released at the end") {
	// Arrange
	TestAction action("ai_test_run");
	AIGameInputPlayer player;
	REQUIRE(player.parse(_steps(R"([{"type": "action", "action": "ai_test_run", "pressed": true}, {"type": "mouse_motion", "relative": [50, 0]}, {"type": "wait", "ms": 200}])")).is_empty());
	Vector<Ref<InputEvent>> start, during, end;

	// Act
	player.tick(0, Vector2(), start);
	player.tick(20, Vector2(), during);
	const bool done = player.tick(300, Vector2(), end);

	// Assert
	REQUIRE(start.size() == 1);
	CHECK(_action_event(start, 0)->is_pressed());
	REQUIRE(during.size() == 1);
	CHECK(Ref<InputEventMouseMotion>(during[0]).is_valid());
	CHECK(done);
	REQUIRE(end.size() == 1);
	CHECK(_action_event(end, 0).is_valid());
	CHECK_FALSE(_action_event(end, 0)->is_pressed());
}

TEST_CASE("[AI][GameBridge] hold_frames releases after that many frames, however long they take") {
	// Arrange
	AIGameInputPlayer player;
	REQUIRE(player.parse(_steps(R"([{"type": "key", "key": "W", "hold_frames": 3}])")).is_empty());
	Vector<Ref<InputEvent>> events;
	int frames_until_release = 0;
	bool done = false;

	// Act: one frame every 500 ms, as in a game that is still loading.
	for (int frame = 0; frame < 10 && !done; frame++) {
		done = player.tick(uint64_t(frame) * 500, Vector2(), events);
		frames_until_release = frame;
	}

	// Assert
	CHECK(done);
	CHECK(frames_until_release == 3);
	REQUIRE(events.size() == 2);
	CHECK(events[0]->is_pressed());
	CHECK_FALSE(events[1]->is_pressed());
}

TEST_CASE("[AI][GameBridge] A sequence longer than 60 seconds is refused") {
	// Arrange
	AIGameInputPlayer player;

	// Act
	const String err = player.parse(_steps(R"([{"type": "wait", "ms": 30000}, {"type": "wait", "ms": 30000}, {"type": "wait", "ms": 1000}])"));

	// Assert
	CHECK(err.contains("Split it"));
}

// AIGameBridge

struct BridgeFixture {
	AIGameBridge *bridge = nullptr;
	GameProbe probe;
	Node3D *main = nullptr;
	CharacterBody3D *player = nullptr;

	BridgeFixture() {
		bridge = memnew(AIGameBridge);
		bridge->set_reply_sink(callable_mp(&probe, &GameProbe::on_bridge_reply));
		main = memnew(Node3D);
		main->set_name("Main");
		SceneTree::get_singleton()->get_root()->add_child(main);
		player = memnew(CharacterBody3D);
		player->set_name("Player");
		main->add_child(player);
		player->set_position(Vector3(1, 2, 3));
		Node3D *mesh = memnew(Node3D);
		mesh->set_name("Mesh");
		player->add_child(mesh);
		Node3D *rock = memnew(Node3D);
		rock->set_name("Rock");
		main->add_child(rock);
	}

	~BridgeFixture() {
		SceneTree::get_singleton()->get_root()->remove_child(main);
		memdelete(main);
		memdelete(bridge);
	}

	Dictionary send(const String &p_command, const String &p_args_json) {
		probe.replies = 0;
		probe.last_reply = Dictionary();
		bridge->handle_command(p_command, 7, p_args_json.is_empty() ? Dictionary() : Dictionary(JSON::parse_string(p_args_json)));
		return probe.last_reply;
	}
};

TEST_CASE("[AI][GameBridge][SceneTree] tree filtered by type finds the player with its path and position") {
	// Arrange
	BridgeFixture f;

	// Act
	const Dictionary filtered = f.send("tree", R"({"root": "/root/Main", "type": "CharacterBody3D"})");
	const Dictionary shallow = f.send("tree", R"({"root": "/root/Main", "depth": 1})");

	// Assert
	REQUIRE(bool(filtered["ok"]));
	const Array nodes = filtered["nodes"];
	REQUIRE(nodes.size() == 1);
	const Dictionary player = nodes[0];
	CHECK(String(player["path"]) == "/root/Main/Player");
	CHECK(String(player["type"]) == "CharacterBody3D");
	CHECK(Array(player["global_position"]) == Array(ai_runtime_to_json(Vector3(1, 2, 3))));
	CHECK(String(filtered["text"]).contains("/root/Main/Player (CharacterBody3D)"));
	REQUIRE(bool(shallow["ok"]));
	CHECK(int(shallow["count"]) == 3); // Main, Player, Rock; Player's Mesh is below the depth limit.
	CHECK(String(shallow["text"]).contains("Player (CharacterBody3D) at [1.0, 2.0, 3.0] +1 children"));
}

TEST_CASE("[AI][GameBridge][SceneTree] get returns a body summary and the requested properties") {
	// Arrange
	BridgeFixture f;
	f.player->set_velocity(Vector3(3, 0, 4));

	// Act
	const Dictionary result = f.send("get", R"({"node_path": "/root/Main/Player", "properties": ["position:y", "velocity", "nope"]})");

	// Assert
	REQUIRE(bool(result["ok"]));
	const Dictionary node = result["node"];
	CHECK(String(node["path"]) == "/root/Main/Player");
	CHECK(double(node["speed"]) == doctest::Approx(5.0));
	CHECK(node.has("is_on_floor"));
	CHECK(bool(node["can_process"]));
	CHECK(String(node["process_mode"]) == "inherit");
	const Dictionary props = result["properties"];
	CHECK(double(props["position:y"]) == doctest::Approx(2.0));
	CHECK(Array(props["velocity"]).size() == 3);
	CHECK(Array(result["missing"]) == Array(JSON::parse_string(R"(["nope"])")));
}

TEST_CASE("[AI][GameBridge][SceneTree] set converts JSON arrays to vectors, and one invalid value changes nothing") {
	// Arrange
	BridgeFixture f;

	// Act
	const Dictionary bad = f.send("set", R"({"node_path": "/root/Main/Player", "properties": {"position": [5, 6, 7], "visible": "maybe"}})");
	const Vector3 after_bad = f.player->get_position();
	const Dictionary good = f.send("set", R"({"node_path": "Main/Player", "properties": {"position": [5, 6, 7], "rotation_degrees:y": 90}})");

	// Assert
	CHECK_FALSE(bool(bad["ok"]));
	CHECK(String(bad["error"]).contains("visible"));
	CHECK(after_bad.is_equal_approx(Vector3(1, 2, 3)));
	REQUIRE(bool(good["ok"]));
	CHECK(f.player->get_position().is_equal_approx(Vector3(5, 6, 7)));
	CHECK(f.player->get_rotation_degrees().y == doctest::Approx(90.0));
}

TEST_CASE("[AI][GameBridge][SceneTree] call converts arguments to the declared types and returns the result") {
	// Arrange
	BridgeFixture f;

	// Act
	const Dictionary moved = f.send("call", R"({"node_path": "/root/Main/Player", "method": "translate", "args": [[1, 0, 0]]})");
	const Dictionary count = f.send("call", R"({"node_path": "/root/Main", "method": "get_child_count"})");
	const Dictionary missing = f.send("call", R"({"node_path": "/root/Main", "method": "explode"})");

	// Assert
	REQUIRE(bool(moved["ok"]));
	CHECK(f.player->get_position().is_equal_approx(Vector3(2, 2, 3)));
	REQUIRE(bool(count["ok"]));
	CHECK(int(count["result"]) == 2);
	CHECK_FALSE(bool(missing["ok"]));
	CHECK(String(missing["error"]).contains("no method 'explode'"));
}

TEST_CASE("[AI][GameBridge][SceneTree] Unknown nodes and commands get a clear error") {
	// Arrange
	BridgeFixture f;

	// Act
	const Dictionary no_node = f.send("get", R"({"node_path": "/root/Nowhere"})");
	const Dictionary no_command = f.send("dance", "");

	// Assert
	CHECK_FALSE(bool(no_node["ok"]));
	CHECK(String(no_node["error"]).contains("Node not found"));
	CHECK_FALSE(bool(no_command["ok"]));
	CHECK(String(no_command["error"]).contains("Unknown game bridge command"));
}

TEST_CASE("[AI][GameBridge][SceneTree] input presses the action in Input and replies once the sequence is over") {
	// Arrange
	BridgeFixture f;
	TestAction action("ai_test_forward");
	Input *input = Input::get_singleton();

	// Act
	f.send("input", R"({"steps": [{"type": "action", "action": "ai_test_forward", "hold_ms": 500}]})");
	const int replies_after_request = f.probe.replies;
	f.bridge->poll(1000);
	input->flush_buffered_events();
	const bool pressed_during_hold = input->is_action_pressed("ai_test_forward");
	f.bridge->poll(1200);
	const int replies_during_hold = f.probe.replies;
	f.bridge->poll(1600);
	input->flush_buffered_events();
	const bool pressed_after = input->is_action_pressed("ai_test_forward");

	// Assert
	CHECK(replies_after_request == 0);
	CHECK(pressed_during_hold);
	CHECK(replies_during_hold == 0);
	CHECK_FALSE(pressed_after);
	CHECK(f.probe.replies == 1);
	CHECK(int(f.probe.last_id) == 7);
	CHECK(bool(f.probe.last_reply["ok"]));
	CHECK(int(f.probe.last_reply["events"]) == 2);
	CHECK(f.bridge->get_pending_jobs() == 0);
}

TEST_CASE("[AI][GameBridge] wait replies after the requested time has passed") {
	// Arrange
	AIGameBridge bridge;
	GameProbe probe;
	bridge.set_reply_sink(callable_mp(&probe, &GameProbe::on_bridge_reply));

	// Act
	bridge.handle_command("wait", 3, Dictionary(JSON::parse_string(R"({"ms": 250})")));
	bridge.poll(5000);
	const int replies_early = probe.replies;
	bridge.poll(5260);

	// Assert
	CHECK(replies_early == 0);
	CHECK(probe.replies == 1);
	CHECK(int(probe.last_reply["waited_ms"]) == 260);
}

TEST_CASE("[AI][GameBridge] encode_image downscales to max_size and encodes JPEG and PNG") {
	// Arrange
	Ref<Image> image = Image::create_empty(400, 200, false, Image::FORMAT_RGBA8);
	image->fill(Color(1, 0, 0));

	// Act
	const Dictionary jpeg = AIGameBridge::encode_image(image, 100, "jpeg");
	const Dictionary png = AIGameBridge::encode_image(image, 1000, "png");
	const Dictionary empty = AIGameBridge::encode_image(Ref<Image>(), 100, "jpeg");

	// Assert
	REQUIRE(bool(jpeg["ok"]));
	CHECK(int(jpeg["width"]) == 100);
	CHECK(int(jpeg["height"]) == 50);
	CHECK(String(jpeg["media_type"]) == "image/jpeg");
	const PackedByteArray jpeg_bytes = jpeg["data"];
	REQUIRE(jpeg_bytes.size() > 2);
	CHECK(jpeg_bytes[0] == 0xFF);
	CHECK(jpeg_bytes[1] == 0xD8);
	REQUIRE(bool(png["ok"]));
	CHECK(int(png["width"]) == 400);
	const PackedByteArray png_bytes = png["data"];
	REQUIRE(png_bytes.size() > 4);
	CHECK(png_bytes[1] == 'P');
	CHECK_FALSE(bool(empty["ok"]));
}

TEST_CASE("[AI][GameBridge] Runtime JSON conversion builds vectors, colors and enums and refuses objects from text") {
	// Arrange
	Variant vec, color, enum_value, transform;

	// Act
	const String vec_err = ai_runtime_from_json(JSON::parse_string("{\"x\": 1, \"y\": 2}"), Variant::VECTOR2, PROPERTY_HINT_NONE, String(), vec);
	const String color_err = ai_runtime_from_json("#ff0000", Variant::COLOR, PROPERTY_HINT_NONE, String(), color);
	const String enum_err = ai_runtime_from_json("Always", Variant::INT, PROPERTY_HINT_ENUM, "Inherit,Pausable,WhenPaused,Always,Disabled", enum_value);
	const String object_err = ai_runtime_from_json("Object(Node,\"name\":\"x\")", Variant::TRANSFORM3D, PROPERTY_HINT_NONE, String(), transform);

	// Assert
	CHECK(vec_err.is_empty());
	CHECK(Vector2(vec) == Vector2(1, 2));
	CHECK(color_err.is_empty());
	CHECK(Color(color).is_equal_approx(Color(1, 0, 0)));
	CHECK(enum_err.is_empty());
	CHECK(int(enum_value) == 3);
	CHECK(object_err.contains("objects cannot be created"));
}

// AIGameRequestRouter

TEST_CASE("[AI][GameRouter] A request goes to the active session and its reply is delivered once") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	transport.active_session = 2;
	router.set_transport(&transport);
	GameProbe probe;
	Dictionary args;
	args["root"] = "/root";

	// Act
	const uint64_t id = router.request("tree", args, 10000, callable_mp(&probe, &GameProbe::on_router_reply), 0);
	Dictionary reply;
	reply["ok"] = true;
	reply["count"] = 4;
	router.on_reply(2, int64_t(id), reply);
	router.on_reply(2, int64_t(id), reply); // Duplicate.
	router.poll(20000);

	// Assert
	REQUIRE(transport.sent.size() == 1);
	CHECK(transport.sent[0].session == 2);
	CHECK(transport.sent[0].message == "ai:tree");
	CHECK(uint64_t(int64_t(transport.sent[0].data[0])) == id);
	CHECK(Dictionary(transport.sent[0].data[1])["root"] == Variant("/root"));
	CHECK(probe.replies == 1);
	CHECK(int(probe.last_reply["count"]) == 4);
	CHECK(router.get_pending_count() == 0);
}

TEST_CASE("[AI][GameRouter] Without a running game a request fails at once and suggests game_run") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	transport.active_session = -1;
	router.set_transport(&transport);
	GameProbe probe;

	// Act
	const uint64_t id = router.request("status", Dictionary(), 10000, callable_mp(&probe, &GameProbe::on_router_reply), 0);

	// Assert
	CHECK(id == 0);
	CHECK(transport.sent.is_empty());
	CHECK(probe.replies == 1);
	CHECK_FALSE(bool(probe.last_reply["ok"]));
	CHECK(String(probe.last_reply["error"]).contains("game_run"));
}

TEST_CASE("[AI][GameRouter] A request times out with a clear error and its late reply is ignored") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	router.set_transport(&transport);
	GameProbe probe;
	const uint64_t id = router.request("screenshot", Dictionary(), 10000, callable_mp(&probe, &GameProbe::on_router_reply), 1000);

	// Act
	router.poll(10999);
	const int replies_before_deadline = probe.replies;
	router.poll(11000);
	Dictionary late;
	late["ok"] = true;
	router.on_reply(0, int64_t(id), late);

	// Assert
	CHECK(replies_before_deadline == 0);
	CHECK(probe.replies == 1);
	CHECK_FALSE(bool(probe.last_reply["ok"]));
	CHECK(String(probe.last_reply["error"]).contains("did not answer 'screenshot' within 10.0 s"));
}

TEST_CASE("[AI][GameRouter] Pending requests fail when their game session stops") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	router.set_transport(&transport);
	GameProbe probe;
	router.request("input", Dictionary(), 10000, callable_mp(&probe, &GameProbe::on_router_reply), 0);

	// Act
	router.on_session_stopped(0, 100);

	// Assert
	CHECK(probe.replies == 1);
	CHECK(String(probe.last_reply["error"]).contains("stopped before answering 'input'"));
	CHECK(router.get_pending_count() == 0);
	const Array output = router.get_output(0, 10);
	REQUIRE(output.size() == 1);
	CHECK(String(Dictionary(output[0])["type"]) == "session");
}

TEST_CASE("[AI][GameRouter] wait_ready pings the game once it connects and answers with its status") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	transport.active_session = -1;
	router.set_transport(&transport);
	GameProbe probe;
	router.wait_ready(5000, callable_mp(&probe, &GameProbe::on_router_reply), 0);

	// Act
	router.poll(100); // No game yet.
	const int sent_before_connect = transport.sent.size();
	transport.active_session = 0;
	router.poll(200);
	router.poll(300); // A ping is in flight: no second one.
	REQUIRE(transport.sent.size() == 1);
	Dictionary status;
	status["ok"] = true;
	status["fps"] = 60;
	status["current_scene"] = Dictionary();
	router.on_reply(0, transport.sent[0].data[0], status);
	router.poll(400);

	// Assert
	CHECK(sent_before_connect == 0);
	CHECK(transport.sent[0].message == "ai:status");
	CHECK(probe.replies == 1);
	CHECK(bool(probe.last_reply["ok"]));
	CHECK(int(Dictionary(probe.last_reply["status"])["fps"]) == 60);
}

TEST_CASE("[AI][GameRouter] wait_ready keeps pinging while the game has not loaded its main scene yet") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	router.set_transport(&transport);
	GameProbe probe;
	router.wait_ready(5000, callable_mp(&probe, &GameProbe::on_router_reply), 0);
	Dictionary booting;
	booting["ok"] = true;
	booting["process_frames"] = 0;
	Dictionary scene;
	scene["file"] = "res://main.tscn";
	Dictionary loaded = booting.duplicate();
	loaded["current_scene"] = scene;

	// Act
	router.poll(100);
	REQUIRE(transport.sent.size() == 1);
	router.on_reply(0, transport.sent[0].data[0], booting);
	const int replies_while_booting = probe.replies;
	router.poll(200);
	REQUIRE(transport.sent.size() == 2);
	router.on_reply(0, transport.sent[1].data[0], loaded);

	// Assert
	CHECK(replies_while_booting == 0);
	CHECK(probe.replies == 1);
	CHECK(String(Dictionary(Dictionary(probe.last_reply["status"])["current_scene"])["file"]) == "res://main.tscn");
}

TEST_CASE("[AI][GameRouter] wait_ready fails after its timeout when no game connects") {
	// Arrange
	AIGameRequestRouter router;
	FakeGameTransport transport;
	transport.active_session = -1;
	router.set_transport(&transport);
	GameProbe probe;
	router.wait_ready(5000, callable_mp(&probe, &GameProbe::on_router_reply), 0);

	// Act
	router.poll(4999);
	const int replies_early = probe.replies;
	router.poll(5000);
	router.poll(6000);

	// Assert
	CHECK(replies_early == 0);
	CHECK(probe.replies == 1);
	CHECK(String(probe.last_reply["error"]).contains("did not connect"));
}

TEST_CASE("[AI][GameRouter] Runtime errors raised from a script point at the script line, not the engine") {
	// Arrange
	Dictionary error = JSON::parse_string(R"({"message": "health is low", "file": "core/variant/variant_utility.cpp", "line": 1034,
			"stack": [{"file": "res://player.gd", "line": 29, "function": "take_damage"}]})");
	Dictionary engine_error = JSON::parse_string(R"({"message": "Bad index", "file": "scene/main/node.cpp", "line": 12, "stack": []})");

	// Act
	const String script_line = AIGameRequestRouter::format_runtime_error(error);
	const String engine_line = AIGameRequestRouter::format_runtime_error(engine_error);

	// Assert
	CHECK(script_line == "health is low (res://player.gd:29 in take_damage)");
	CHECK(engine_line == "Bad index (scene/main/node.cpp:12)");
}

TEST_CASE("[AI][GameRouter] Game output keeps the newest lines and filters by since_id") {
	// Arrange
	AIGameRequestRouter router;
	router.set_output_capacity(3);
	for (int i = 1; i <= 5; i++) {
		router.push_output(0, i == 4 ? "error" : "log", "line " + itos(i), i);
	}

	// Act
	const Array all = router.get_output(0, 10);
	const Array newer = router.get_output(4, 10);
	const Array limited = router.get_output(0, 1);

	// Assert
	REQUIRE(all.size() == 3);
	CHECK(String(Dictionary(all[0])["text"]) == "line 3");
	CHECK(String(Dictionary(all[1])["type"]) == "error");
	REQUIRE(newer.size() == 1);
	CHECK(String(Dictionary(newer[0])["text"]) == "line 5");
	REQUIRE(limited.size() == 1);
	CHECK(String(Dictionary(limited[0])["text"]) == "line 5");
	CHECK(router.get_last_output_id() == 5);
}

// Tools, through the executor, the router and an in-process bridge.

struct ToolsFixture {
	AIGameRequestRouter router;
	FakeGameTransport transport;
	Loopback loopback;
	BridgeFixture game;
	UndoRedo *undo_redo = nullptr;
	AIOpsExecutor *executor = AIOpsExecutor::get_singleton();

	ToolsFixture() {
		router.set_transport(&transport);
		loopback.router = &router;
		transport.bridge = game.bridge;
		game.bridge->set_reply_sink(callable_mp(&loopback, &Loopback::on_bridge_reply));
		undo_redo = memnew(UndoRedo);
		AIEditorToolContext::set_test_overrides(game.main, undo_redo);
		ai_register_editor_tools();
		executor->set_approval_mode(AIApprovalMode::AUTO_UNDOABLE);
	}

	~ToolsFixture() {
		executor->poll(1000000);
		ai_unregister_editor_tools();
		AIEditorToolContext::set_test_overrides(nullptr, nullptr);
		memdelete(undo_redo);
	}

	Dictionary run(const String &p_tool, const String &p_args_json) {
		game.probe.done_calls = 0;
		const Dictionary args = p_args_json.is_empty() ? Dictionary() : Dictionary(JSON::parse_string(p_args_json));
		executor->submit(p_tool, args, "test", callable_mp(&game.probe, &GameProbe::on_done));
		executor->poll(1000000);
		return game.probe.done_calls == 1 ? game.probe.last_result : Dictionary();
	}
};

TEST_CASE("[AI][GameTools][SceneTree] Game tools are registered with the documented risks") {
	// Arrange
	ToolsFixture f;
	AIToolRegistry *registry = AIToolRegistry::get_singleton();

	// Act
	const Vector<String> read_tools = { "game_screenshot", "game_get_tree", "game_get_properties", "game_status", "game_wait", "game_get_output" };

	// Assert
	for (const String &name : read_tools) {
		REQUIRE_MESSAGE(registry->has_tool(name), name);
		CHECK_MESSAGE(registry->get_tool(name)->get_risk() == AIRisk::READ, name);
	}
	CHECK(registry->get_tool("game_input")->get_risk() == AIRisk::RUNTIME);
	CHECK(registry->get_tool("game_set_properties")->get_risk() == AIRisk::RUNTIME);
	CHECK(registry->get_tool("game_call_method")->get_risk() == AIRisk::EXECUTE);
	CHECK(registry->get_tool("game_input")->is_async());
	CHECK(Dictionary(Dictionary(registry->get_tool("game_run")->get_input_schema()["properties"])).has("wait_ready"));
}

TEST_CASE("[AI][GameTools][SceneTree] game_get_tree and game_set_properties reach the live game through the router") {
	// Arrange
	ToolsFixture f;

	// Act
	const AIToolResult tree = AIToolResult::from_dict(f.run("game_get_tree", R"({"root": "/root/Main", "name_contains": "play"})"));
	const AIToolResult set = AIToolResult::from_dict(f.run("game_set_properties", R"({"node_path": "/root/Main/Player", "properties": {"position": [0, 10, 0]}})"));

	// Assert
	CHECK_FALSE(tree.is_error);
	CHECK(tree.text.contains("1 nodes under /root/Main"));
	CHECK(tree.text.contains("/root/Main/Player (CharacterBody3D)"));
	CHECK_FALSE(set.is_error);
	CHECK(f.game.player->get_position().is_equal_approx(Vector3(0, 10, 0)));
	REQUIRE(f.transport.sent.size() == 2);
	CHECK(f.transport.sent[1].message == "ai:set");
}

TEST_CASE("[AI][GameTools][SceneTree] Game tools without a running game fail with a hint to start it") {
	// Arrange
	ToolsFixture f;
	f.transport.active_session = -1;

	// Act
	const AIToolResult status = AIToolResult::from_dict(f.run("game_status", ""));
	const AIToolResult output = AIToolResult::from_dict(f.run("game_get_output", ""));

	// Assert
	CHECK(status.is_error);
	CHECK(status.text.contains("No game is running"));
	CHECK_FALSE(output.is_error);
	CHECK(output.text.contains("No new game output"));
}

} // namespace TestAIGameBridge
