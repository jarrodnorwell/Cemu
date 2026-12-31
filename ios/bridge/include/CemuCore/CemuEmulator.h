#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

@class CemuEmulator;
@class CemuGame;
@class CemuInput;
@class MTKView;
@class UIImage;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT __attribute__((visibility("default"))) NSErrorDomain const CemuErrorDomain;

typedef NS_ERROR_ENUM(CemuErrorDomain, CemuError) {
	/// A folder could not be created or is not writable
	CemuErrorFolders = 1,
	/// iOS refused the 6 GB of address space the emulated memory needs. The app lacks the
	/// com.apple.developer.kernel.extended-virtual-addressing entitlement.
	CemuErrorAddressSpace,
	/// The GPU is older than the A14 / M1 generation or misses a required feature
	CemuErrorGPUNotSupported,
	/// No rendering view was set, or it has no size yet
	CemuErrorNoRenderingView,
	/// The operation is not possible while a game is running, or only while one is running
	CemuErrorInvalidState,
	/// The file is not a Wii U game, or is damaged
	CemuErrorInvalidGame,
	/// The disc image is encrypted and keys.txt has no key for it, or title.tik is missing
	CemuErrorMissingKey,
	/// The game was found but its files could not be opened
	CemuErrorMountFailed,
	/// Any other failure reported by the core
	CemuErrorInternal,
};

typedef NS_ENUM(NSInteger, CemuCPUMode) {
	/// Recompiler if a debugger or JIT enabler is attached, otherwise interpreter
	CemuCPUModeAutomatic,
	/// Always use the recompiler. The app is killed by iOS if it has no permission to run generated code.
	CemuCPUModeRecompiler,
	/// No generated code. Works everywhere, but is much slower than the recompiler.
	CemuCPUModeInterpreter,
};

typedef NS_ENUM(NSInteger, CemuState) {
	CemuStateStopped,
	CemuStateBooting,
	CemuStateRunning,
	CemuStateStopping,
};

/// All methods are called on the main queue.
@protocol CemuEmulatorDelegate <NSObject>
@optional
- (void)emulator:(CemuEmulator *)emulator didChangeState:(CemuState)state;
/// About once a second while a game runs
- (void)emulator:(CemuEmulator *)emulator didUpdateFramesPerSecond:(double)framesPerSecond;
/// Text the desktop version would show in an error dialog
- (void)emulator:(CemuEmulator *)emulator didReportErrorWithTitle:(NSString *)title message:(NSString *)message;
@end

/// The emulator core. There is one per process.
///
/// Unless noted otherwise, use it from the main thread. Completion handlers are called on the main queue.
__attribute__((visibility("default")))
@interface CemuEmulator : NSObject

@property (class, nonatomic, readonly) CemuEmulator *sharedEmulator NS_SWIFT_NAME(shared);

@property (nonatomic, weak, nullable) id<CemuEmulatorDelegate> delegate;
@property (nonatomic, readonly) CemuState state;
@property (nonatomic, readonly) CemuInput *input;

#pragma mark Folders

/// Creates the folder structure Cemu needs inside the given folder, or in Documents/Cemu if it is nil. Existing files are kept.
/// Must be the first call. The root folder cannot be changed after games were loaded or booted.
- (BOOL)initializeFoldersAtURL:(nullable NSURL *)rootFolder error:(NSError **)error
	NS_SWIFT_NAME(initializeFolders(at:));

@property (nonatomic, readonly, copy, nullable) NSURL *rootFolder;
/// Copy games here (.wud, .wux, .wua, .wuhb, or extracted folders with code, content and meta)
@property (nonatomic, readonly, copy, nullable) NSURL *gamesFolder;
/// Emulated internal storage: installed titles, updates, DLC and save games
@property (nonatomic, readonly, copy, nullable) NSURL *mlcFolder;
/// Disc keys, one per line. Only needed for encrypted .wud and .wux images.
@property (nonatomic, readonly, copy, nullable) NSURL *keysFile;
@property (nonatomic, readonly, copy, nullable) NSURL *logFile;

/// Folders that are searched in addition to gamesFolder. The app has to hold access to security scoped URLs itself.
@property (nonatomic, copy) NSArray<NSURL *> *additionalGameFolders;

#pragma mark Games

/// Scans the games folders and mlc01.
- (void)loadInstalledGamesWithCompletion:(void (^)(NSArray<CemuGame *> *games, NSError *_Nullable error))completion
	NS_SWIFT_ASYNC_NAME(installedGames());

/// Reads the icon from the game files. image is nil if the game has none.
- (void)loadIconForGame:(CemuGame *)game completion:(void (^)(UIImage *_Nullable image))completion
	NS_SWIFT_NAME(loadIcon(for:completion:));

#pragma mark Rendering

/// Makes the core draw into the view's CAMetalLayer. The TV picture is shown.
///
/// The view must not be drawn by anything else: its own draw loop is turned off, and the core follows its size.
/// Set it before booting a game. It can only be changed or removed while no game is running.
- (BOOL)setRenderingView:(nullable MTKView *)view error:(NSError **)error
	NS_SWIFT_NAME(setRenderingView(_:));
@property (nonatomic, readonly, nullable) MTKView *renderingView;

/// Optional second view that shows the GamePad screen at the same time. Same rules as renderingView.
- (BOOL)setGamePadView:(nullable MTKView *)view error:(NSError **)error
	NS_SWIFT_NAME(setGamePadView(_:));
@property (nonatomic, readonly, nullable) MTKView *gamePadView;

/// Shows the GamePad screen in the main rendering view instead of the TV picture. Can be toggled while a game runs.
@property (nonatomic) BOOL showsGamePadScreen;

/// Resolution scale of the drawables relative to the native scale of the screen, 1 by default. Applied at the next layout.
@property (nonatomic) CGFloat drawableScale;

#pragma mark Running games

/// YES if a debugger or JIT enabler gave this process permission to run generated code.
@property (class, nonatomic, readonly, getter=isJITAvailable) BOOL JITAvailable;

/// Applied when the next game boots.
@property (nonatomic) CemuCPUMode CPUMode;

/// If YES (the default) an AVAudioSession with the playback category is activated when a game boots.
@property (nonatomic) BOOL managesAudioSession;

/// 0 to 100
@property (nonatomic) NSInteger volume;

- (void)bootGame:(CemuGame *)game completion:(void (^)(NSError *_Nullable error))completion
	NS_SWIFT_NAME(boot(_:completion:));

/// Boots any file or folder Cemu can open, including .rpx and .elf homebrew.
- (void)bootFileAtURL:(NSURL *)url completion:(void (^)(NSError *_Nullable error))completion
	NS_SWIFT_NAME(bootFile(at:completion:));

/// Halts the game at the next frame. Happens automatically while the app is in the background.
@property (nonatomic, getter=isPaused) BOOL paused;

- (void)stopWithCompletion:(nullable void (^)(void))completion
	NS_SWIFT_NAME(stop(completion:));

- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
