#import "CemuGame+Internal.h"

// The public enum and the C++ one are converted with a cast
static_assert((int)bridge::Button::A == CemuButtonA);
static_assert((int)bridge::Button::ZR == CemuButtonZR);
static_assert((int)bridge::Button::Home == CemuButtonHome);
static_assert((int)bridge::Button::Right == CemuButtonRight);
static_assert((int)bridge::Button::StickR == CemuButtonRightStick);
static_assert((int)bridge::ControllerType::Pro == CemuControllerTypeProController);

@implementation CemuInput

+ (NSInteger)maximumPlayers
{
	return bridge::kMaxPlayers;
}

- (instancetype)initPrivate
{
	return [super init];
}

- (BOOL)setControllerType:(CemuControllerType)type forPlayer:(NSInteger)player
{
	return bridge::SetControllerType((int)player, (bridge::ControllerType)type);
}

- (CemuControllerType)controllerTypeForPlayer:(NSInteger)player
{
	return (CemuControllerType)bridge::GetControllerType((int)player);
}

- (void)setButton:(CemuButton)button pressed:(BOOL)pressed forPlayer:(NSInteger)player
{
	bridge::SetButton((int)player, (bridge::Button)button, pressed);
}

- (void)setStick:(CemuStick)stick x:(float)x y:(float)y forPlayer:(NSInteger)player
{
	bridge::SetStick((int)player, stick == CemuStickRight, x, y);
}

- (void)setTouchAtPoint:(CGPoint)point forPlayer:(NSInteger)player
{
	bridge::SetTouch((int)player, true, (float)point.x, (float)point.y);
}

- (void)endTouchForPlayer:(NSInteger)player
{
	bridge::SetTouch((int)player, false, 0, 0);
}

- (void)resetPlayer:(NSInteger)player
{
	bridge::ResetInput((int)player);
}

@end
