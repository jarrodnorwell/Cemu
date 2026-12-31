#include "CemuIOS.h"
#include "Common/precompiled.h"
#include "input/InputManager.h"
#include "input/api/Controller.h"
#include "input/emulated/ProController.h"
#include "input/emulated/VPADController.h"

#include "BridgeCore.h"

using bridge::Button;
using bridge::ControllerType;

namespace
{
	// Written by the host app, polled by Cemu's input thread
	struct PlayerState
	{
		std::atomic<uint32> buttons{0};
		std::atomic<float> leftX{0}, leftY{0}, rightX{0}, rightY{0};
		std::atomic<uint64> touch{0}; // 0 when released, otherwise 1 << 32 | x << 16 | y

		void Reset()
		{
			buttons = 0;
			leftX = leftY = rightX = rightY = 0;
			touch = 0;
		}
	};

	std::array<PlayerState, bridge::kMaxPlayers> s_players;
	std::array<ControllerType, bridge::kMaxPlayers> s_types{ControllerType::GamePad};
	std::mutex s_typesMutex;
	bool s_coreReady = false;

	class BridgeController : public ControllerBase
	{
	  public:
		explicit BridgeController(size_t player)
			: ControllerBase(fmt::format("ios_{}", player), fmt::format("iOS controller {}", player + 1)), m_player(s_players[player])
		{
			// The first state is taken as the resting position, so record a neutral one instead of whatever is held right now
			m_default_state = {};
			m_is_calibrated = true;
			Settings settings{};
			settings.axis.deadzone = 0.08f;
			settings.rotation.deadzone = 0.08f;
			set_settings(settings);
		}

		std::string_view api_name() const override { return "iOS"; }
		InputAPI::Type api() const override { return InputAPI::Keyboard; } // never saved or looked up
		bool is_connected() override { return true; }

		ControllerState raw_state() override
		{
			ControllerState state{};
			const uint32 buttons = m_player.buttons.load(std::memory_order_relaxed);
			for (uint32 i = 0; i < (uint32)Button::Count; i++)
			{
				if (buttons & (1u << i))
					state.buttons.SetButtonState(i, true);
			}
			state.axis = {m_player.leftX.load(std::memory_order_relaxed), m_player.leftY.load(std::memory_order_relaxed)};
			state.rotation = {m_player.rightX.load(std::memory_order_relaxed), m_player.rightY.load(std::memory_order_relaxed)};
			return state;
		}

		bool has_position() override
		{
			return m_player.touch.load(std::memory_order_relaxed) != 0;
		}

		glm::vec2 get_position() override
		{
			const uint64 touch = m_player.touch.load(std::memory_order_relaxed);
			return {(float)((touch >> 16) & 0xFFFF) / 65535.0f, (float)(touch & 0xFFFF) / 65535.0f};
		}

		glm::vec2 get_prev_position() override { return get_position(); }

		PositionVisibility GetPositionVisibility() override
		{
			return has_position() ? PositionVisibility::FULL : PositionVisibility::NONE;
		}

	  private:
		PlayerState& m_player;
	};

	// VPADController and ProController use the same names for their buttons, but not the same values
	template<typename T>
	void MapButtons(EmulatedController& emulated, const ControllerPtr& controller)
	{
		const std::pair<uint64, Button> buttons[] = {
			{T::kButtonId_A, Button::A}, {T::kButtonId_B, Button::B}, {T::kButtonId_X, Button::X}, {T::kButtonId_Y, Button::Y},
			{T::kButtonId_L, Button::L}, {T::kButtonId_R, Button::R}, {T::kButtonId_ZL, Button::ZL}, {T::kButtonId_ZR, Button::ZR},
			{T::kButtonId_Plus, Button::Plus}, {T::kButtonId_Minus, Button::Minus}, {T::kButtonId_Home, Button::Home},
			{T::kButtonId_Up, Button::Up}, {T::kButtonId_Down, Button::Down}, {T::kButtonId_Left, Button::Left}, {T::kButtonId_Right, Button::Right},
			{T::kButtonId_StickL, Button::StickL}, {T::kButtonId_StickR, Button::StickR},
		};
		for (const auto& [mapping, button] : buttons)
			emulated.set_mapping(mapping, controller, (uint64)button);

		// up is positive
		const std::pair<uint64, uint64> axes[] = {
			{T::kButtonId_StickL_Up, kAxisYP}, {T::kButtonId_StickL_Down, kAxisYN}, {T::kButtonId_StickL_Left, kAxisXN}, {T::kButtonId_StickL_Right, kAxisXP},
			{T::kButtonId_StickR_Up, kRotationYP}, {T::kButtonId_StickR_Down, kRotationYN}, {T::kButtonId_StickR_Left, kRotationXN}, {T::kButtonId_StickR_Right, kRotationXP},
		};
		for (const auto& [mapping, axis] : axes)
			emulated.set_mapping(mapping, controller, axis);
	}

	void ConnectPlayer(size_t player, ControllerType type)
	{
		auto& manager = InputManager::instance();
		manager.delete_controller(player);
		if (type == ControllerType::None)
			return;
		const auto emulatedType = type == ControllerType::GamePad ? EmulatedController::VPAD : EmulatedController::Pro;
		auto emulated = manager.set_controller(player, emulatedType);
		if (!emulated)
			return;
		emulated->clear_controllers();
		emulated->clear_mappings();
		ControllerPtr controller = std::make_shared<BridgeController>(player);
		emulated->add_controller(controller);
		if (type == ControllerType::GamePad)
			MapButtons<VPADController>(*emulated, controller);
		else
			MapButtons<ProController>(*emulated, controller);
	}

	bool IsPlayer(int player)
	{
		return player >= 0 && player < bridge::kMaxPlayers;
	}
} // namespace

namespace bridge
{
	void InitInput()
	{
		std::scoped_lock lock(s_typesMutex);
		s_coreReady = true;
		for (int i = 0; i < kMaxPlayers; i++)
			ConnectPlayer(i, s_types[i]);
	}

	bool SetControllerType(int player, ControllerType type)
	{
		if (!IsPlayer(player))
			return false;
		std::scoped_lock lock(s_typesMutex);
		if (s_types[player] == type)
			return true;
		size_t sameKind = 0;
		for (int i = 0; i < kMaxPlayers; i++)
			sameKind += i != player && s_types[i] == type;
		if (type == ControllerType::GamePad && sameKind >= InputManager::kMaxVPADControllers)
			return false;
		if (type == ControllerType::Pro && sameKind >= InputManager::kMaxWPADControllers)
			return false;
		s_types[player] = type;
		if (s_coreReady)
			ConnectPlayer(player, type);
		return true;
	}

	ControllerType GetControllerType(int player)
	{
		std::scoped_lock lock(s_typesMutex);
		return IsPlayer(player) ? s_types[player] : ControllerType::None;
	}

	void SetButton(int player, Button button, bool pressed)
	{
		if (!IsPlayer(player) || button >= Button::Count)
			return;
		const uint32 mask = 1u << (uint32)button;
		if (pressed)
			s_players[player].buttons |= mask;
		else
			s_players[player].buttons &= ~mask;
	}

	void SetStick(int player, bool right, float x, float y)
	{
		if (!IsPlayer(player))
			return;
		auto clean = [](float v) { return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f; };
		auto& state = s_players[player];
		(right ? state.rightX : state.leftX) = clean(x);
		(right ? state.rightY : state.leftY) = clean(y);
	}

	void SetTouch(int player, bool down, float x, float y)
	{
		if (!IsPlayer(player))
			return;
		auto pack = [](float v) { return (uint64)(std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) * 65535.0f : 0.0f); };
		s_players[player].touch = down ? (1ull << 32 | pack(x) << 16 | pack(y)) : 0;
	}

	void ResetInput(int player)
	{
		if (IsPlayer(player))
			s_players[player].Reset();
	}
} // namespace bridge
