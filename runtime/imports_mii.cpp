// nn::mii: the Mii library.  The game links part of it statically and imports the rest.  The Mii face data lives in the
// console's system files, which a PC does not have, so this keeps the game's set-up code working with an empty Mii database:
// no Miis exist, colours are a neutral grey and every accessor answers 0.  Constructors and destructors must hand `this` back in r0.
#include "host.h"
#include <unordered_map>

// The game keeps a CalculateSizeAndAlignment on its stack and it is only 4 bytes: the running size.  Anything written
// after those 4 bytes lands on the game's saved registers, so the alignment is kept here on the host instead.
static std::unordered_map<uint32_t, uint32_t> g_mii_align;

static void mii_add(Ctx* c) {      // CalculateSizeAndAlignment::AddSizeWithAlignment(size, alignment[, ...])
    uint32_t t = c->r[0], n = c->r[1], a = c->r[2] ? c->r[2] : 1;
    WR32(t, (RD32(t) + a - 1) / a * a + n);
    uint32_t& m = g_mii_align[t]; if (m == 0) m = 1; if (a > m) m = a;
}
static void mii_grey(Ctx* c) {     // a colour comes back through a hidden pointer in r0
    float v[3] = {0.6f, 0.6f, 0.6f}; if (c->r[0]) memcpy(HP(c->r[0]), v, 12);
}
IMPORT("nn::mii::CharInfoAccessor::CharInfoAccessor(nn::mii::CharInfo const&)") { }   // constructor/destructor: r0 (this) stays as it is
IMPORT("nn::mii::GetFavoriteColor(nn::mii::FavoriteColor, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetExpressionCount(int)") { RET(c, 0); }
IMPORT("nn::mii::CharInfoAccessor::GetFavoriteColor() const") { RET(c, 0); }
IMPORT("nn::mii::CharInfoAccessor::GetGender() const") { RET(c, 0); }
IMPORT("nn::mii::Database::Initialize()") { RET(c, 0); }
IMPORT("nn::mii::Database::BuildRandom(nn::mii::CharInfo*, nn::mii::RandomDesc const&)") { RET(c, 0); }
IMPORT("nn::mii::Database::Get(int*, nn::mii::CharInfoElement*, int, int)") { if (c->r[1]) WR32(c->r[1], 0); RET(c, 0); }
IMPORT("nn::mii::Database::Finalize()") { }
IMPORT("nn::mii::Database::Database()") { }   // constructor/destructor: r0 (this) stays as it is
IMPORT("nn::mii::Database::~Database()") { }   // constructor/destructor: r0 (this) stays as it is
IMPORT("nn::mii::GetSkinColor(int, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::CharInfoAccessor::GetNickname(nn::mii::Nickname*, int) const") { RET(c, 0); }
IMPORT("nn::mii::CharInfoAccessor::GetSkinColor() const") { RET(c, 0); }
IMPORT("nn::mii::CharInfoAccessor::IsValid() const") { RET(c, 0); }
IMPORT("nn::mii::CharInfoAccessor::GetBuild() const") { RET(c, 0); }
IMPORT("nn::mii::CharInfoAccessor::GetHeight() const") { RET(c, 0); }
IMPORT("nn::mii::Nickname::IsValid() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::ParamCharInfoAccessor(nn::mii::CharInfo const&)") { }   // constructor/destructor: r0 (this) stays as it is
IMPORT("nn::mii::detail::BufferAllocator::Advance(unsigned int)") { uint32_t t = c->r[0], p = RD32(t); WR32(t, p + c->r[1]); RET(c, p); }
IMPORT("nn::mii::detail::BufferAllocator::AlignUp(unsigned int)") { uint32_t t = c->r[0], a = c->r[1] ? c->r[1] : 1, p = (RD32(t) + a - 1) / a * a; WR32(t, p); RET(c, p); }
IMPORT("nn::mii::detail::BufferAllocator::BufferAllocator(void*, unsigned int)") { uint32_t t = c->r[0]; WR32(t, c->r[1]); WR32(t + 4, c->r[1] + c->r[2]); RET(c, t); }
IMPORT("nn::mii::detail::BufferAllocator::~BufferAllocator()") { }   // constructor/destructor: r0 (this) stays as it is
IMPORT("nn::mii::ParamCharInfoAccessor::IsValid() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetGender() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetHairColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetBeardColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetFacelineColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetFavoriteColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::IsSpecial() const") { RET(c, 0); }
IMPORT("nn::mii::detail::CalculateSizeAndAlignment::AddSizeWithAlignment(unsigned int, unsigned int)") { mii_add(c); }
IMPORT("nn::mii::detail::CalculateSizeAndAlignment::AddSize(unsigned int)") { uint32_t t = c->r[0]; WR32(t, RD32(t) + c->r[1]); }
IMPORT("nn::mii::detail::CalculateSizeAndAlignment::CalculateSizeAndAlignment()") { uint32_t t = c->r[0]; WR32(t, 0); g_mii_align[t] = 1; RET(c, t); }
IMPORT("nn::mii::detail::CalculateSizeAndAlignment::~CalculateSizeAndAlignment()") { g_mii_align.erase(c->r[0]); }   // constructor/destructor: r0 (this) stays as it is
IMPORT("nn::mii::detail::CalculateSizeAndAlignment::GetSize() const") { uint32_t t = c->r[0], a = g_mii_align.count(t) ? g_mii_align[t] : 1; RET(c, (RD32(t) + a - 1) / a * a); }
IMPORT("nn::mii::GetSkinColor(nn::mii::FacelineColor, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetCommonColor(nn::mii::CommonColor, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetNoselineColor(nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::detail::CalculateSizeAndAlignment::AddSizeWithAlignment(unsigned int, unsigned int, int)") { mii_add(c); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetHairFlip() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetHairType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetNoseType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetBeardType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetGlassType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetNoseScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetGlassColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetGlassScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetFacelineType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetNoseY() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetGlassY() const") { RET(c, 0); }
IMPORT("nn::mii::GetWrinkleColor(nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetFacelineMake() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetFacelineWrinkle() const") { RET(c, 0); }
IMPORT("nn::mii::GetMoleColor(nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetEyeRedColor(nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetEyeBlueColor(nn::mii::CommonColor, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetEyeGreenColor(nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetMouthRedColor(nn::mii::CommonColor, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetMouthBlueColor(nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::GetMouthGreenColor(nn::mii::CommonColor, nn::mii::GammaType)") { mii_grey(c); }
IMPORT("nn::mii::detail::GetEyeRotateOffset(nn::mii::EyeType)") { RET(c, 0); }
IMPORT("nn::mii::detail::GetEyebrowRotateOffset(nn::mii::EyebrowType)") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowX() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowY() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMoleType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeAspect() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeRotate() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMoleScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMouthType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMustacheY() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMouthColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMouthScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMouthAspect() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowColor() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMustacheType() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowAspect() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyebrowRotate() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMustacheScale() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeX() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetEyeY() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMoleX() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMoleY() const") { RET(c, 0); }
IMPORT("nn::mii::ParamCharInfoAccessor::GetMouthY() const") { RET(c, 0); }
