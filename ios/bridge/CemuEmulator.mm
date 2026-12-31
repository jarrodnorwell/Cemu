#import <CemuCore/CemuCore.h>

#import <AVFoundation/AVFoundation.h>
#import <MetalKit/MetalKit.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>

#import "CemuGame+Internal.h"

#include <algorithm>
#include <typeinfo>
#include <unistd.h>

double CemuCoreVersionNumber = 1.0;
NSErrorDomain const CemuErrorDomain = @"info.cemu.CemuCore";

extern "C" int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);

static NSString *ToNSString(const std::string &s)
{
	return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

extern "C" std::type_info *__cxa_current_exception_type(void); // <cxxabi.h>

std::string bridge::DescribeCurrentException(std::string &callStack)
{
	@try
	{
		throw;
	}
	@catch (NSException *exception)
	{
		NSString *stack = [exception.callStackSymbols componentsJoinedByString:@"\n"];
		NSLog(@"CemuCore: %@: %@\n%@", exception.name, exception.reason, stack);
		callStack = stack.UTF8String ?: "";
		return [NSString stringWithFormat:@"%@: %@", exception.name, exception.reason].UTF8String ?: "Objective-C exception";
	}
	@catch (...)
	{
		const std::type_info *type = __cxa_current_exception_type();
		return std::string("Exception of type ") + (type ? type->name() : "unknown");
	}
}

static NSError *MakeError(CemuError code, NSString *message)
{
	return [NSError errorWithDomain:CemuErrorDomain code:code userInfo:@{NSLocalizedDescriptionKey : message}];
}

static NSError *ToNSError(const bridge::Status &status)
{
	CemuError code = CemuErrorInternal;
	switch (status.result)
	{
	case bridge::Result::Ok: return nil;
	case bridge::Result::Folders: code = CemuErrorFolders; break;
	case bridge::Result::AddressSpace: code = CemuErrorAddressSpace; break;
	case bridge::Result::GPUNotSupported: code = CemuErrorGPUNotSupported; break;
	case bridge::Result::InvalidGame: code = CemuErrorInvalidGame; break;
	case bridge::Result::MissingKey: code = CemuErrorMissingKey; break;
	case bridge::Result::MountFailed: code = CemuErrorMountFailed; break;
	case bridge::Result::Internal: code = CemuErrorInternal; break;
	}
	return MakeError(code, ToNSString(status.message));
}

// Icons are uncompressed 24 or 32 bit TGA files, which UIImage cannot read
static UIImage *ImageFromTGA(const std::vector<uint8_t> &tga)
{
	if (tga.size() < 18 || tga[2] != 2)
		return nil;
	const size_t width = tga[12] | tga[13] << 8;
	const size_t height = tga[14] | tga[15] << 8;
	const size_t bytesPerPixel = tga[16] / 8;
	const size_t offset = 18 + tga[0];
	const bool topDown = (tga[17] & 0x20) != 0;
	if (width == 0 || height == 0 || width > 4096 || height > 4096 || (bytesPerPixel != 3 && bytesPerPixel != 4) ||
		tga.size() < offset + width * height * bytesPerPixel)
		return nil;

	NSMutableData *pixels = [NSMutableData dataWithLength:width * height * 4];
	auto *out = (uint8_t *)pixels.mutableBytes;
	for (size_t y = 0; y < height; y++)
	{
		const uint8_t *row = tga.data() + offset + (topDown ? y : height - 1 - y) * width * bytesPerPixel;
		for (size_t x = 0; x < width; x++, out += 4, row += bytesPerPixel)
		{
			const uint32_t alpha = bytesPerPixel == 4 ? row[3] : 255;
			out[0] = (uint8_t)(row[2] * alpha / 255);
			out[1] = (uint8_t)(row[1] * alpha / 255);
			out[2] = (uint8_t)(row[0] * alpha / 255);
			out[3] = (uint8_t)alpha;
		}
	}
	CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
	CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
	CGImageRef cgImage = CGImageCreate(width, height, 8, 32, width * 4, colorSpace,
		(CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big, provider, nullptr, false, kCGRenderingIntentDefault);
	UIImage *image = cgImage ? [UIImage imageWithCGImage:cgImage] : nil;
	CGImageRelease(cgImage);
	CGColorSpaceRelease(colorSpace);
	CGDataProviderRelease(provider);
	return image;
}

// Fills the rendering view and reports its size changes. UIKit does not guarantee key-value observing for the size of a view
// or its layer, but it always resizes and lays out subviews.
@interface CemuSizeTrackingView : UIView
@property (nonatomic, copy) void (^sizeChanged)(void);
@end

@implementation CemuSizeTrackingView
- (void)setFrame:(CGRect)frame
{
	[super setFrame:frame];
	if (_sizeChanged)
		_sizeChanged();
}

- (void)setBounds:(CGRect)bounds
{
	[super setBounds:bounds];
	if (_sizeChanged)
		_sizeChanged();
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	if (_sizeChanged)
		_sizeChanged();
}

- (void)didMoveToWindow // another screen can have another scale
{
	[super didMoveToWindow];
	if (_sizeChanged)
		_sizeChanged();
}
@end

@implementation CemuEmulator
{
	CemuSizeTrackingView *_mainSizeTracker;
	CemuSizeTrackingView *_padSizeTracker;
	dispatch_queue_t _queue; // everything that touches the core, except input, sizes and flags
	BOOL _foldersReady;
	BOOL _coreStarting; // paths are fixed from the first use of the core on
	BOOL _inBackground;
}

+ (CemuEmulator *)sharedEmulator
{
	static CemuEmulator *shared;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		shared = [[CemuEmulator alloc] initPrivate];
	});
	return shared;
}

- (instancetype)initPrivate
{
	if ((self = [super init]))
	{
		_queue = dispatch_queue_create("info.cemu.CemuCore", DISPATCH_QUEUE_SERIAL);
		_input = [[CemuInput alloc] initPrivate];
		_additionalGameFolders = @[];
		_drawableScale = 1.0;
		_managesAudioSession = YES;
		_volume = 100;

		__weak CemuEmulator *weakSelf = self;
		bridge::Callbacks callbacks;
		callbacks.error = [weakSelf](const std::string &title, const std::string &message) {
			NSString *titleString = ToNSString(title);
			NSString *messageString = ToNSString(message);
			dispatch_async(dispatch_get_main_queue(), ^{
				CemuEmulator *emulator = weakSelf;
				id<CemuEmulatorDelegate> delegate = emulator.delegate;
				if ([delegate respondsToSelector:@selector(emulator:didReportErrorWithTitle:message:)])
					[delegate emulator:emulator didReportErrorWithTitle:titleString message:messageString];
			});
		};
		callbacks.fps = [weakSelf](double fps) {
			dispatch_async(dispatch_get_main_queue(), ^{
				CemuEmulator *emulator = weakSelf;
				id<CemuEmulatorDelegate> delegate = emulator.delegate;
				if ([delegate respondsToSelector:@selector(emulator:didUpdateFramesPerSecond:)])
					[delegate emulator:emulator didUpdateFramesPerSecond:fps];
			});
		};
		callbacks.processExit = [weakSelf] {
			dispatch_async(dispatch_get_main_queue(), ^{
				[weakSelf stopWithCompletion:nil];
			});
		};
		bridge::SetCallbacks(std::move(callbacks));
		bridge::SetPaused(false);

		NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
		[center addObserver:self selector:@selector(applicationDidEnterBackground) name:UIApplicationDidEnterBackgroundNotification object:nil];
		[center addObserver:self selector:@selector(applicationWillEnterForeground) name:UIApplicationWillEnterForegroundNotification object:nil];
	}
	return self;
}

#pragma mark Folders

- (BOOL)initializeFoldersAtURL:(NSURL *)rootFolder error:(NSError **)error
{
	if (_coreStarting)
	{
		if (error)
			*error = MakeError(CemuErrorInvalidState, @"The folders cannot be changed after the core was started.");
		return NO;
	}
	NSFileManager *files = [NSFileManager defaultManager];
	if (!rootFolder)
		rootFolder = [[files URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:@"Cemu" isDirectory:YES];
	NSURL *cache = [[files URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:@"Cemu" isDirectory:YES];
	NSURL *data = [[NSBundle bundleForClass:[CemuEmulator class]].resourceURL URLByAppendingPathComponent:@"CemuData" isDirectory:YES];
	if (![files fileExistsAtPath:data.path])
	{
		if (error)
			*error = MakeError(CemuErrorInternal, @"CemuData is missing from CemuCore.framework.");
		return NO;
	}

	bridge::Paths paths;
	paths.executable = [NSBundle mainBundle].executablePath.fileSystemRepresentation ?: "";
	paths.root = rootFolder.fileSystemRepresentation;
	paths.cache = cache.fileSystemRepresentation;
	paths.bundledData = data.fileSystemRepresentation;
	const bridge::Status status = bridge::CreateFolders(paths);
	if (!status)
	{
		if (error)
			*error = ToNSError(status);
		return NO;
	}
	_rootFolder = [rootFolder copy];
	_foldersReady = YES;
	return YES;
}

- (NSURL *)gamesFolder
{
	return [_rootFolder URLByAppendingPathComponent:@"games" isDirectory:YES];
}

- (NSURL *)mlcFolder
{
	return [_rootFolder URLByAppendingPathComponent:@"mlc01" isDirectory:YES];
}

- (NSURL *)keysFile
{
	return [_rootFolder URLByAppendingPathComponent:@"keys.txt" isDirectory:NO];
}

- (NSURL *)logFile
{
	return [_rootFolder URLByAppendingPathComponent:@"log.txt" isDirectory:NO];
}

// Runs the block on the core's queue once the core is up
- (void)performWithCore:(void (^)(NSError *error))block
{
	NSError *error = nil;
	if (!_foldersReady && ![self initializeFoldersAtURL:nil error:&error])
	{
		dispatch_async(_queue, ^{
			block(error);
		});
		return;
	}
	_coreStarting = YES;
	dispatch_async(_queue, ^{
		block(ToNSError(bridge::InitCore()));
	});
}

#pragma mark Games

- (void)loadInstalledGamesWithCompletion:(void (^)(NSArray<CemuGame *> *, NSError *))completion
{
	NSArray<NSURL *> *additionalFolders = [_additionalGameFolders copy];
	[self performWithCore:^(NSError *error) {
		NSMutableArray<CemuGame *> *games = [NSMutableArray array];
		if (!error)
		{
			NSArray<NSURL *> *urls = [@[ self.gamesFolder ] arrayByAddingObjectsFromArray:additionalFolders];
			std::vector<std::string> paths;
			for (NSURL *url in urls)
				paths.emplace_back(url.fileSystemRepresentation);
			for (const bridge::Game &game : bridge::LoadGames(paths))
				[games addObject:[[CemuGame alloc] initWithGame:game]];
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			completion(games, error);
		});
	}];
}

- (void)loadIconForGame:(CemuGame *)game completion:(void (^)(UIImage *))completion
{
	const uint64_t titleID = game.titleID;
	[self performWithCore:^(NSError *error) {
		UIImage *image = error ? nil : ImageFromTGA(bridge::LoadIconTGA(titleID));
		dispatch_async(dispatch_get_main_queue(), ^{
			completion(image);
		});
	}];
}

#pragma mark Rendering

- (BOOL)setRenderingView:(MTKView *)view error:(NSError **)error
{
	if (![self attachView:view replacing:_renderingView padView:NO error:error])
		return NO;
	_renderingView = view;
	return YES;
}

- (BOOL)setGamePadView:(MTKView *)view error:(NSError **)error
{
	if (![self attachView:view replacing:_gamePadView padView:YES error:error])
		return NO;
	_gamePadView = view;
	return YES;
}

- (BOOL)attachView:(MTKView *)view replacing:(MTKView *)oldView padView:(BOOL)padView error:(NSError **)error
{
	if (_state != CemuStateStopped)
	{
		if (error)
			*error = MakeError(CemuErrorInvalidState, @"The rendering view can only be changed while no game is running.");
		return NO;
	}
	if (view)
	{
		id<MTLDevice> device = view.device ?: MTLCreateSystemDefaultDevice();
		if (!device || ![device supportsFamily:MTLGPUFamilyApple7])
		{
			if (error)
				*error = MakeError(CemuErrorGPUNotSupported, @"An A14 or M1 class GPU or newer is required.");
			return NO;
		}
		view.device = device;
	}
	CemuSizeTrackingView *oldTracker = padView ? _padSizeTracker : _mainSizeTracker;
	oldTracker.sizeChanged = nil;
	[oldTracker removeFromSuperview];

	if (view)
	{
		// The core acquires and presents the drawables on its own thread
		view.paused = YES;
		view.enableSetNeedsDisplay = NO;
		view.autoResizeDrawable = NO;
		view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
		view.framebufferOnly = YES;
		view.delegate = nil;
		// While the view rotates the last frame still has the old shape. Keep its proportions instead of stretching it.
		view.contentMode = UIViewContentModeScaleAspectFit;
		// The core only acquires drawables from the layer. It must not change a view's layer from its own threads.
		CAMetalLayer *layer = (CAMetalLayer *)view.layer;
		layer.device = view.device;
		layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
		layer.framebufferOnly = YES;
	}
	bridge::SetSurface(padView, view ? (__bridge void *)view.layer : nullptr);
	if (view)
	{
		[self updateSizeOfView:view padView:padView];
	}
	CemuSizeTrackingView *tracker = nil;
	if (view)
	{
		tracker = [[CemuSizeTrackingView alloc] initWithFrame:view.bounds];
		tracker.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
		tracker.userInteractionEnabled = NO;
		tracker.hidden = YES;
		__weak CemuEmulator *weakSelf = self;
		__weak MTKView *weakView = view;
		tracker.sizeChanged = ^{
			MTKView *strongView = weakView;
			if (strongView)
				[weakSelf updateSizeOfView:strongView padView:padView];
		};
		[view insertSubview:tracker atIndex:0];
	}
	if (padView)
		_padSizeTracker = tracker;
	else
		_mainSizeTracker = tracker;
	return YES;
}

- (void)updateSizeOfView:(MTKView *)view padView:(BOOL)padView
{
	const CGFloat screenScale = view.window ? view.window.screen.nativeScale : [UIScreen mainScreen].nativeScale;
	const CGFloat scale = screenScale * _drawableScale;
	const CGSize size = view.bounds.size;
	const int width = (int)(size.width * scale);
	const int height = (int)(size.height * scale);
	if (width <= 0 || height <= 0)
		return;
	bridge::SetSurfaceSize(padView, width, height, scale);
	const CGSize drawableSize = CGSizeMake(width, height);
	CAMetalLayer *layer = (CAMetalLayer *)view.layer;
	if (!CGSizeEqualToSize(view.drawableSize, drawableSize))
		view.drawableSize = drawableSize;
	if (!CGSizeEqualToSize(layer.drawableSize, drawableSize))
		layer.drawableSize = drawableSize;
}

- (void)setDrawableScale:(CGFloat)drawableScale
{
	_drawableScale = std::clamp(drawableScale, (CGFloat)0.1, (CGFloat)4.0);
	if (_renderingView)
		[self updateSizeOfView:_renderingView padView:NO];
	if (_gamePadView)
		[self updateSizeOfView:_gamePadView padView:YES];
}

- (void)setShowsGamePadScreen:(BOOL)showsGamePadScreen
{
	_showsGamePadScreen = showsGamePadScreen;
	bridge::SetShowsPadOnMain(showsGamePadScreen);
}

#pragma mark Running games

+ (BOOL)isJITAvailable
{
	// iOS lets a process execute memory it wrote itself once a debugger is or was attached (CS_DEBUGGED)
	uint32_t flags = 0;
	if (csops(getpid(), 0 /* CS_OPS_STATUS */, &flags, sizeof(flags)) != 0)
		return NO;
	return (flags & 0x10000000 /* CS_DEBUGGED */) != 0;
}

- (BOOL)shouldUseRecompiler
{
	switch (_CPUMode)
	{
	case CemuCPUModeRecompiler:
		return YES;
	case CemuCPUModeInterpreter:
		return NO;
	case CemuCPUModeAutomatic:
		break;
	}
	// From iOS 26 on many devices also need the debugger to approve every code page. CS_DEBUGGED does not tell if that is the case.
	if (@available(iOS 26.0, *))
		return NO;
	return [CemuEmulator isJITAvailable];
}

- (void)changeState:(CemuState)state
{
	if (_state == state)
		return;
	_state = state;
	id<CemuEmulatorDelegate> delegate = self.delegate;
	if ([delegate respondsToSelector:@selector(emulator:didChangeState:)])
		[delegate emulator:self didChangeState:state];
}

- (void)bootGame:(CemuGame *)game completion:(void (^)(NSError *))completion
{
	const uint64_t titleID = game.titleID;
	[self bootWithPreparation:^{
		return bridge::PrepareTitle(titleID);
	} completion:completion];
}

- (void)bootFileAtURL:(NSURL *)url completion:(void (^)(NSError *))completion
{
	NSURL *file = [url copy];
	[self bootWithPreparation:^{
		return bridge::PrepareFile(file.fileSystemRepresentation);
	} completion:completion];
}

- (void)bootWithPreparation:(bridge::Status (^)(void))prepare completion:(void (^)(NSError *))completion
{
	NSError *error = nil;
	if (_state != CemuStateStopped)
		error = MakeError(CemuErrorInvalidState, @"A game is already running.");
	else if (!_renderingView)
		error = MakeError(CemuErrorNoRenderingView, @"Set a rendering view before booting a game.");
	else
	{
		[_renderingView layoutIfNeeded];
		[self updateSizeOfView:_renderingView padView:NO];
		if (_gamePadView)
			[self updateSizeOfView:_gamePadView padView:YES];
		if (_renderingView.bounds.size.width <= 0 || _renderingView.bounds.size.height <= 0)
			error = MakeError(CemuErrorNoRenderingView, @"The rendering view has no size yet.");
	}
	if (error)
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			completion(error);
		});
		return;
	}

	[self changeState:CemuStateBooting];
	self.paused = NO;
	const BOOL useRecompiler = [self shouldUseRecompiler];
	const int volume = (int)_volume;
	if (_managesAudioSession)
	{
		AVAudioSession *session = [AVAudioSession sharedInstance];
		[session setCategory:AVAudioSessionCategoryPlayback error:nil];
		[session setPreferredIOBufferDuration:0.01 error:nil];
		[session setActive:YES error:nil];
	}
	[self performWithCore:^(NSError *coreError) {
		NSError *bootError = coreError;
		if (!bootError)
		{
			bridge::SetUseRecompiler(useRecompiler);
			bridge::Status status = prepare();
			if (status)
			{
				bridge::SetVolume(volume);
				status = bridge::Launch();
			}
			bootError = ToNSError(status);
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			[self changeState:bootError ? CemuStateStopped : CemuStateRunning];
			completion(bootError);
		});
	}];
}

- (void)stopWithCompletion:(void (^)(void))completion
{
	if (_state != CemuStateRunning)
	{
		// Nothing to do, or a boot or stop is on its way. The queue is serial, so report back after that.
		dispatch_async(_queue, ^{
			dispatch_async(dispatch_get_main_queue(), ^{
				if (completion)
					completion();
			});
		});
		return;
	}
	[self changeState:CemuStateStopping];
	bridge::SetPaused(false); // a halted GPU thread could not exit
	dispatch_async(_queue, ^{
		bridge::Stop();
		dispatch_async(dispatch_get_main_queue(), ^{
			[self changeState:CemuStateStopped];
			self.paused = NO;
			if (completion)
				completion();
		});
	});
}

- (void)setVolume:(NSInteger)volume
{
	_volume = std::clamp(volume, (NSInteger)0, (NSInteger)100);
	const int value = (int)_volume;
	if (_coreStarting)
	{
		dispatch_async(_queue, ^{
			bridge::SetVolume(value);
		});
	}
}

- (void)setPaused:(BOOL)paused
{
	_paused = paused;
	[self updatePaused];
}

- (void)updatePaused
{
	if (_state != CemuStateStopping)
		bridge::SetPaused(_paused || _inBackground);
}

- (void)applicationDidEnterBackground
{
	_inBackground = YES;
	[self updatePaused];
}

- (void)applicationWillEnterForeground
{
	_inBackground = NO;
	[self updatePaused];
}

@end
