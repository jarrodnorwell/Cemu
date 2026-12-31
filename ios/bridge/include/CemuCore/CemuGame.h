#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_OPTIONS(NSUInteger, CemuGameRegion) {
	CemuGameRegionJapan = 1 << 0,
	CemuGameRegionUSA = 1 << 1,
	CemuGameRegionEurope = 1 << 2,
	CemuGameRegionAustralia = 1 << 3,
	CemuGameRegionChina = 1 << 4,
	CemuGameRegionKorea = 1 << 5,
	CemuGameRegionTaiwan = 1 << 6,
};

/// An installed game: a disc image, .wua/.wuhb archive or extracted folder in a games folder, or a title in mlc01.
__attribute__((visibility("default")))
@interface CemuGame : NSObject

/// 64 bit Wii U title id
@property (nonatomic, readonly) uint64_t titleID;
/// Title id as 16 lowercase hex digits, usable as a stable identifier
@property (nonatomic, readonly, copy) NSString *titleIDString;
@property (nonatomic, readonly, copy) NSString *name;
/// Location of the base game
@property (nonatomic, readonly, copy) NSURL *fileURL;
@property (nonatomic, readonly) CemuGameRegion region;
/// Version that will run, which is the version of the update if there is one
@property (nonatomic, readonly) NSUInteger version;
@property (nonatomic, readonly) BOOL hasUpdate;
@property (nonatomic, readonly) BOOL hasDLC;

- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
