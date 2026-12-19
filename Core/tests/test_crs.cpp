// Coordinate reference systems (SPEC 8.1, coordinate reference systems): WKT 1 and 2 (projected,
// geographic, compound, bound, engineering), units and their sizes, and
// malformed input. Only recognized: no EPSG database, no reprojection.

#include <catch_amalgamated.hpp>

#include <string>

#include "io/CoordinateSystem.hpp"

using namespace pointloom::io;

namespace {

CoordinateSystem wkt(const std::string& text) {
  CoordinateSystem crs;
  REQUIRE(parseWkt(text, crs));
  CHECK(crs.source == CrsSource::Wkt);
  return crs;
}

const char* kUtm50Wkt1 =
    R"wkt(PROJCS["WGS 84 / UTM zone 50N",GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563,AUTHORITY["EPSG","7030"]],AUTHORITY["EPSG","6326"]],PRIMEM["Greenwich",0,AUTHORITY["EPSG","8901"]],UNIT["degree",0.0174532925199433,AUTHORITY["EPSG","9122"]],AUTHORITY["EPSG","4326"]],PROJECTION["Transverse_Mercator"],PARAMETER["latitude_of_origin",0],PARAMETER["central_meridian",117],PARAMETER["scale_factor",0.9996],PARAMETER["false_easting",500000],PARAMETER["false_northing",0],UNIT["metre",1,AUTHORITY["EPSG","9001"]],AXIS["Easting",EAST],AXIS["Northing",NORTH],AUTHORITY["EPSG","32650"]])wkt";

}  // namespace

TEST_CASE("WKT 1: projected, geographic, compound, engineering", "[crs][wkt]") {
  SECTION("projected in metres; the base CRS's units and codes are not the CRS's own") {
    const CoordinateSystem crs = wkt(kUtm50Wkt1);
    CHECK(crs.name == "WGS 84 / UTM zone 50N");
    CHECK(crs.epsg == 32650);
    CHECK_FALSE(crs.geographic);
    CHECK(crs.horizontal.kind == UnitKind::Metre);
    CHECK(crs.vertical.kind == UnitKind::Metre);
    CHECK(crs.wkt == kUtm50Wkt1);
  }
  SECTION("US survey feet") {
    const CoordinateSystem crs = wkt(
        R"wkt(PROJCS["NAD83 / California zone 3 (ftUS)",GEOGCS["NAD83",UNIT["degree",0.0174532925199433]],PROJECTION["Lambert_Conformal_Conic_2SP"],UNIT["US survey foot",0.3048006096012192,AUTHORITY["EPSG","9003"]],AUTHORITY["EPSG","2227"]])wkt");
    CHECK(crs.epsg == 2227);
    CHECK(crs.horizontal.kind == UnitKind::UsSurveyFoot);
    CHECK(crs.horizontal.metresPerUnit == Catch::Approx(1200.0 / 3937.0));
    CHECK(crs.vertical.kind == UnitKind::UsSurveyFoot);
  }
  SECTION("geographic: degrees, vertical metres") {
    const CoordinateSystem crs = wkt(
        R"wkt(GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563]],PRIMEM["Greenwich",0],UNIT["degree",0.0174532925199433],AUTHORITY["EPSG","4326"]])wkt");
    CHECK(crs.geographic);
    CHECK(crs.epsg == 4326);
    CHECK(crs.horizontal.kind == UnitKind::Degree);
    CHECK(crs.horizontal.metresPerUnit == Catch::Approx(kMetresPerDegree));
    CHECK(crs.vertical.kind == UnitKind::Metre);
  }
  SECTION("compound: horizontal and vertical parts") {
    const CoordinateSystem crs = wkt(
        R"wkt(COMPD_CS["NAD83 / UTM zone 15N + NAVD88 height (ft)",PROJCS["NAD83 / UTM zone 15N",GEOGCS["NAD83",UNIT["degree",0.0174532925199433]],PROJECTION["Transverse_Mercator"],UNIT["metre",1],AUTHORITY["EPSG","26915"]],VERT_CS["NAVD88 height (ft)",VERT_DATUM["North American Vertical Datum 1988",2005],UNIT["foot",0.3048],AXIS["Up",UP],AUTHORITY["EPSG","8228"]]])wkt");
    CHECK(crs.name == "NAD83 / UTM zone 15N + NAVD88 height (ft)");
    CHECK(crs.epsg == 26915);
    CHECK(crs.horizontal.kind == UnitKind::Metre);
    CHECK(crs.verticalName == "NAVD88 height (ft)");
    CHECK(crs.verticalEpsg == 8228);
    CHECK(crs.vertical.kind == UnitKind::Foot);
  }
  SECTION("parentheses, escaped quotes, engineering CRS") {
    CoordinateSystem crs = wkt(R"wkt(PROJCS("a ""quoted"" name",UNIT("metre",1)))wkt");
    CHECK(crs.name == R"wkt(a "quoted" name)wkt");
    CHECK(crs.horizontal.kind == UnitKind::Metre);
    crs = wkt(R"wkt(LOCAL_CS["site grid",LOCAL_DATUM["site",0],UNIT["kilometre",1000],AXIS["X",EAST]])wkt");
    CHECK(crs.name == "site grid");
    CHECK(crs.horizontal.kind == UnitKind::Other);
    CHECK(crs.horizontal.metresPerUnit == 1000.0);
    CHECK(crs.horizontal.name == "kilometre");
  }
}

TEST_CASE("WKT 2: projected, geographic, compound, bound", "[crs][wkt]") {
  SECTION("geographic 3D with a separate height axis in feet") {
    const CoordinateSystem crs = wkt(
        R"(GEOGCRS["WGS 84",CS[ellipsoidal,3],AXIS["latitude",north,ANGLEUNIT["degree",0.0174532925199433]],)"
        R"(AXIS["longitude",east,ANGLEUNIT["degree",0.0174532925199433]],AXIS["height",up,LENGTHUNIT["foot",0.3048]]])");
    CHECK(crs.horizontal.kind == UnitKind::Degree);
    CHECK(crs.vertical.kind == UnitKind::Foot);
  }
  SECTION("units on the axes; conversion parameters are not the CRS's unit") {
    const CoordinateSystem crs = wkt(
        R"wkt(PROJCRS["WGS 84 / UTM zone 50N",BASEGEOGCRS["WGS 84",DATUM["World Geodetic System 1984",ELLIPSOID["WGS 84",6378137,298.257223563,LENGTHUNIT["metre",1]]],ANGLEUNIT["degree",0.0174532925199433]],CONVERSION["UTM zone 50N",METHOD["Transverse Mercator"],PARAMETER["False easting",500000,LENGTHUNIT["foot",0.3048]]],CS[Cartesian,2],AXIS["(E)",east,ORDER[1],LENGTHUNIT["metre",1]],AXIS["(N)",north,ORDER[2],LENGTHUNIT["metre",1]],ID["EPSG",32650]])wkt");
    CHECK(crs.name == "WGS 84 / UTM zone 50N");
    CHECK(crs.epsg == 32650);
    CHECK_FALSE(crs.geographic);
    CHECK(crs.horizontal.kind == UnitKind::Metre);
  }
  SECTION("a unit for all axes") {
    const CoordinateSystem crs = wkt(
        R"wkt(PROJCRS["local feet",BASEGEOGCRS["WGS 84",ANGLEUNIT["degree",0.0174532925199433]],CONVERSION["c",METHOD["m"]],CS[Cartesian,2],AXIS["x",east],AXIS["y",north],LENGTHUNIT["foot",0.3048]])wkt");
    CHECK(crs.horizontal.kind == UnitKind::Foot);
    CHECK(crs.epsg == 0);
  }
  SECTION("geographic and geodetic with an ellipsoidal coordinate system") {
    CoordinateSystem crs = wkt(
        R"wkt(GEOGCRS["WGS 84",DATUM["World Geodetic System 1984",ELLIPSOID["WGS 84",6378137,298.257223563]],CS[ellipsoidal,2],AXIS["latitude",north],AXIS["longitude",east],ANGLEUNIT["degree",0.0174532925199433],ID["EPSG",4326]])wkt");
    CHECK(crs.geographic);
    CHECK(crs.epsg == 4326);
    CHECK(crs.horizontal.kind == UnitKind::Degree);
    crs = wkt(R"wkt(GEODCRS["WGS 84",CS[ellipsoidal,2],AXIS["lat",north,ANGLEUNIT["degree",0.0174532925199433]]])wkt");
    CHECK(crs.geographic);
    CHECK(crs.horizontal.kind == UnitKind::Degree);
  }
  SECTION("compound with a vertical CRS in US survey feet") {
    const CoordinateSystem crs = wkt(
        R"wkt(COMPOUNDCRS["NAD83(2011) / UTM 10N + NAVD88 height (ftUS)",PROJCRS["NAD83(2011) / UTM zone 10N",BASEGEOGCRS["NAD83(2011)",ANGLEUNIT["degree",0.0174532925199433]],CONVERSION["UTM zone 10N",METHOD["Transverse Mercator"]],CS[Cartesian,2],AXIS["easting",east,LENGTHUNIT["metre",1]],AXIS["northing",north,LENGTHUNIT["metre",1]],ID["EPSG",6339]],VERTCRS["NAVD88 height (ftUS)",VDATUM["North American Vertical Datum 1988"],CS[vertical,1],AXIS["gravity-related height (H)",up,LENGTHUNIT["US survey foot",0.304800609601219]],ID["EPSG",6360]]])wkt");
    CHECK(crs.epsg == 6339);
    CHECK(crs.horizontal.kind == UnitKind::Metre);
    CHECK(crs.verticalEpsg == 6360);
    CHECK(crs.vertical.kind == UnitKind::UsSurveyFoot);
  }
  SECTION("bound: the source CRS") {
    const CoordinateSystem crs = wkt(
        R"wkt(BOUNDCRS[SOURCECRS[PROJCRS["CH1903+ / LV95",BASEGEOGCRS["CH1903+",ANGLEUNIT["degree",0.0174532925199433]],CONVERSION["Swiss Oblique Mercator 1995",METHOD["Hotine Oblique Mercator (variant B)"]],CS[Cartesian,2],AXIS["E",east,LENGTHUNIT["metre",1]],AXIS["N",north,LENGTHUNIT["metre",1]],ID["EPSG",2056]]],TARGETCRS[GEOGCRS["WGS 84",CS[ellipsoidal,2],ANGLEUNIT["degree",0.0174532925199433],ID["EPSG",4326]]],ABRIDGEDTRANSFORMATION["CH1903+ to WGS 84",METHOD["Geocentric translations"],PARAMETER["X-axis translation",674.374]]])wkt");
    CHECK(crs.name == "CH1903+ / LV95");
    CHECK(crs.epsg == 2056);
    CHECK(crs.horizontal.kind == UnitKind::Metre);
  }
}

TEST_CASE("WKT: malformed or not a coordinate system", "[crs][wkt]") {
  CoordinateSystem crs;
  crs.name = "unchanged";
  for (const std::string& text : {std::string{}, std::string("nonsense"), std::string(R"wkt(PROJCS["x",UNIT["metre",1])wkt"),
                                  std::string(R"wkt(PROJCS["x" UNIT])wkt"), std::string(R"wkt(PARAM_MT["Affine",PARAMETER["elt_0_0",1]])wkt"),
                                  std::string(R"wkt(PROJCS["unterminated)wkt"), std::string(R"wkt(PROJCS["x",UNIT["metre",1e]])wkt")}) {
    CAPTURE(text);
    CHECK_FALSE(parseWkt(text, crs));
    CHECK(crs.name == "unchanged");
  }
  // Deep nesting is refused, not recursed into without bound.
  std::string deep;
  for (int i = 0; i < 1000; ++i) deep += "A[";
  for (int i = 0; i < 1000; ++i) deep += "]";
  CoordinateSystem untouched;
  CHECK_FALSE(parseWkt(deep, untouched));
  CHECK(untouched.source == CrsSource::None);
}

TEST_CASE("Units: sizes, EPSG codes and defaults", "[crs][units]") {
  CHECK(linearUnit(1.0, "metre").kind == UnitKind::Metre);
  CHECK(linearUnit(0.3048, "foot").kind == UnitKind::Foot);
  CHECK(linearUnit(0.304800609601219, "US survey foot").kind == UnitKind::UsSurveyFoot);
  CHECK(linearUnit(1852.0, "nautical mile").kind == UnitKind::Other);
  CHECK(linearUnit(0.0, "zero").kind == UnitKind::Unspecified);
  CHECK(linearUnit(-1.0, "negative").kind == UnitKind::Unspecified);
  CHECK(angularUnit(0.0174532925199433, "degree").kind == UnitKind::Degree);
  CHECK(angularUnit(1.0, "radian").kind == UnitKind::Other);
  CHECK(unitFromEpsgCode(9001).kind == UnitKind::Metre);
  CHECK(unitFromEpsgCode(9002).kind == UnitKind::Foot);
  CHECK(unitFromEpsgCode(9003).kind == UnitKind::UsSurveyFoot);
  CHECK(unitFromEpsgCode(9102).kind == UnitKind::Degree);
  CHECK(unitFromEpsgCode(9036).metresPerUnit == 1000.0);
  CHECK(unitFromEpsgCode(1234).kind == UnitKind::Unspecified);

  CoordinateSystem crs;
  completeUnits(crs);
  CHECK(crs.horizontal.kind == UnitKind::Unspecified);
  CHECK(crs.vertical.kind == UnitKind::Unspecified);
  crs.horizontal = linearUnit(0.3048, "foot");
  completeUnits(crs);
  CHECK(crs.vertical.kind == UnitKind::Foot);
  CoordinateSystem geo;
  geo.geographic = true;
  completeUnits(geo);
  CHECK(geo.horizontal.kind == UnitKind::Degree);
  CHECK(geo.vertical.kind == UnitKind::Metre);
}
