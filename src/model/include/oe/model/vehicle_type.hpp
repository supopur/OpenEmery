#pragma once

#include <cstdint>

// The role numbers of UnitPrototype::type for vehicles (the VehicleType numbers of the legacy
// script API). Only the ones engine rules branch on; add here, never as a local literal.
namespace oe::model::vehicle_type {

inline constexpr std::int32_t kNone = 0;
inline constexpr std::int32_t kBkf = 1;                  // VT_THW_FGRR_BKF
inline constexpr std::int32_t kBridgeLayer = 2;          // VT_THW_FGRB_BLF
inline constexpr std::int32_t kEkw = 3;                  // VT_THW_FGRI_EKW
inline constexpr std::int32_t kTowTruck = 4;             // VT_FIREFIGHTERS_ASF
inline constexpr std::int32_t kDekonP = 5;               // VT_FIREFIGHTERS_DEKONP
inline constexpr std::int32_t kTurntableLadder = 6;      // VT_FIREFIGHTERS_DLK
inline constexpr std::int32_t kRw = 7;                   // VT_FIREFIGHTERS_RW
inline constexpr std::int32_t kTlf = 8;                  // VT_FIREFIGHTERS_TLF
inline constexpr std::int32_t kLf = 9;                   // VT_FIREFIGHTERS_LF (water bomber when it flies)
inline constexpr std::int32_t kFlb = 10;                 // VT_FIREFIGHTERS_FLB
inline constexpr std::int32_t kLpf = 11;                 // VT_FIREFIGHTERS_LPF
inline constexpr std::int32_t kRescueBoat = 12;          // VT_FIREFIGHTERS_FMB
inline constexpr std::int32_t kBoatTrailer = 13;         // VT_FIREFIGHTERS_TFMB
inline constexpr std::int32_t kPoliceCar = 14;           // VT_POLICE_SW
inline constexpr std::int32_t kPoliceMtw = 15;           // VT_POLICE_MTW
inline constexpr std::int32_t kPoliceHeli = 16;          // VT_POLICE_PHC
inline constexpr std::int32_t kPoliceGetaway = 19;       // VT_POLICE_GETAWAY
inline constexpr std::int32_t kAmbulanceItw = 20;        // VT_AMBULANCE_ITW
inline constexpr std::int32_t kAmbulanceNef = 21;        // VT_AMBULANCE_NEF
inline constexpr std::int32_t kAmbulanceRhc = 22;        // VT_AMBULANCE_RHC
inline constexpr std::int32_t kAmbulanceRhf = 23;        // VT_AMBULANCE_RHF
inline constexpr std::int32_t kAmbulanceRtw = 24;        // VT_AMBULANCE_RTW
inline constexpr std::int32_t kTaxi = 25;                // VT_TAXI
inline constexpr std::int32_t kBus = 26;                 // VT_BUS
inline constexpr std::int32_t kDriverCar = 27;           // VT_DRIVERCAR
inline constexpr std::int32_t kGangsterGetaway = 28;     // VT_GANGSTER_GETAWAY
inline constexpr std::int32_t kTvHeli = 29;              // VT_TV_HELI
inline constexpr std::int32_t kBulldozer = 100;          // VT_THW_FGRR_RL
inline constexpr std::int32_t kThwTrailer = 101;         // VT_THW_FGRR_TRL
inline constexpr std::int32_t kThwRescueHeli = 102;      // VT_THW_FGRT_BH
inline constexpr std::int32_t kFireSquad = 200;          // VT_FIREFIGHTERS_GTF
inline constexpr std::int32_t kPoliceSquad = 300;        // VT_POLICE_GTW
inline constexpr std::int32_t kEvacuationAircraft = 400; // VT_AMBULANCE_TRANSEVAC
inline constexpr std::int32_t kAllSquadVehicles = 500;   // VT_ALL_SQUAD_VEHICLES

} // namespace oe::model::vehicle_type
