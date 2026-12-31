#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, CemuButton) {
	CemuButtonA NS_SWIFT_NAME(a),
	CemuButtonB NS_SWIFT_NAME(b),
	CemuButtonX NS_SWIFT_NAME(x),
	CemuButtonY NS_SWIFT_NAME(y),
	CemuButtonL NS_SWIFT_NAME(l),
	CemuButtonR NS_SWIFT_NAME(r),
	CemuButtonZL NS_SWIFT_NAME(zl),
	CemuButtonZR NS_SWIFT_NAME(zr),
	CemuButtonPlus,
	CemuButtonMinus,
	CemuButtonHome,
	CemuButtonUp,
	CemuButtonDown,
	CemuButtonLeft,
	CemuButtonRight,
	/// Click of the left stick
	CemuButtonLeftStick,
	/// Click of the right stick
	CemuButtonRightStick,
};

typedef NS_ENUM(NSInteger, CemuStick) {
	CemuStickLeft,
	CemuStickRight,
};

typedef NS_ENUM(NSInteger, CemuControllerType) {
	CemuControllerTypeNone,
	/// The Wii U GamePad. Most games need player 0 to have one.
	CemuControllerTypeGamePad,
	CemuControllerTypeProController,
};

/// Button and analog input. Every method can be called from any thread, before or while a game runs.
///
/// Players are numbered from 0. Player 0 starts as a GamePad, the others are disconnected.
__attribute__((visibility("default")))
@interface CemuInput : NSObject

/// Number of players that can be addressed
@property (class, nonatomic, readonly) NSInteger maximumPlayers;

/// Connects, changes or disconnects the emulated controller of a player.
/// Returns NO if the player does not exist or there already are two GamePads.
- (BOOL)setControllerType:(CemuControllerType)type forPlayer:(NSInteger)player
	NS_SWIFT_NAME(setControllerType(_:forPlayer:));
- (CemuControllerType)controllerTypeForPlayer:(NSInteger)player;

- (void)setButton:(CemuButton)button pressed:(BOOL)pressed forPlayer:(NSInteger)player
	NS_SWIFT_NAME(setButton(_:pressed:forPlayer:));

/// x and y range from -1 to 1, up and right are positive, the same as GCControllerDirectionPad.
- (void)setStick:(CemuStick)stick x:(float)x y:(float)y forPlayer:(NSInteger)player
	NS_SWIFT_NAME(setStick(_:x:y:forPlayer:));

/// Touch on the GamePad screen. The point is normalised: (0, 0) is the top left, (1, 1) the bottom right corner.
- (void)setTouchAtPoint:(CGPoint)point forPlayer:(NSInteger)player
	NS_SWIFT_NAME(setTouch(at:forPlayer:));
- (void)endTouchForPlayer:(NSInteger)player;

/// Releases all buttons, sticks and touches of a player. Call it when a physical controller disconnects.
- (void)resetPlayer:(NSInteger)player;

- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
