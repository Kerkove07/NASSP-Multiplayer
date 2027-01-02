/***************************************************************************
  This file is part of Project Apollo - NASSP
  Copyright 2026

  NASSP Multiplayer

  Project Apollo is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  Project Apollo is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with Project Apollo; if not, write to the Free Software
  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA

  See http://nassp.sourceforge.net/license/ for more details.

  **************************************************************************/

/*
* Modifications and additions for NASSP Multiplayer (unofficial fork):
* MULTIPLAYER DSKY CONNECTOR
* Copyright (c) 2026 Cody Kerkove
*
* SPDX-License-Identifier: GPL-2.0-or-later
*/


#ifndef MULTIPLAYER_H_
#define MULTIPLAYER_H_

#include <zmq.hpp>
#include <functional>

#include "connector.h"
#include "MPconnector.h"
#include "MPDskyConnector.h"

#include "fbs/Packet_generated.h"

#include <map>

class Saturn;
class LEM;
class Skylab;
class Crawler;


class Multiplayer
{
public:
	using Callback = std::function<void(const char*)>;

	static Multiplayer& GetInstance();
	
	static struct StateVector
	{
		std::string name;
		std::string rbody;
		VECTOR3 pos;
		VECTOR3 vel;
		MATRIX3 rot;
		VECTOR3 avel;
		VECTOR3 tvec;
		double mjd;
	};

	static struct ThrustVector
	{
		std::string name;
		VECTOR3 tvec;
	};

	// Initialization
	const char* Host();
	const char* Join();
	
	void ToggleLAN();
	bool isLAN() { return ZMQData.useLAN; }

	// Update
	void Update(double simt, double simdt, double mjd);
	void UpdatePost(double simt, double simdt, double mjd);

	// Messaging
	void Broadcast(uint8_t* buf, size_t size);
	bool ReceiveBroadcast();
	
	bool SendExplicit(uint8_t* buf, size_t size);
	bool ReceiveExplicit();
	
	double getSentMb() { return sentBytes / 1024.0 / 1024.0; }
	
	// Message Handling
	void HandleMessage();
	void HandleChatMessage(const Net::Chat* chat);
	void HandleSwitchMessage(const Net::Switch* sw);
	void HandleDskyLightMessage(const Net::DskyLight* light);
	void HandleDskyRegMessage(const Net::DskyRegister* reg);
	void HandleMJDMessage(const Net::MJD* mjd);
	void HandleSeatMessage(const Net::ToggleSeats* seat);
	void HandleFdaiMessage(const Net::FDAI* fai);
	void HandleStateVectorMessage(const Net::StateVector* sv);
	void HandleTimeAccelMessage(const Net::TimeAccel* ta);
	void HandleHandCtrlMessage(const Net::HandController* hc);
	void HandleThrusterMessage(const Net::Thruster* th);
	void HandleRadarMessage(const Net::Radar* rad);
	void HandleCrossPointerMessage(const Net::XPointer* xp);
	// Telemetry Message Handling
	void HandleTelemReq(const Net::TelemReq* tr);

	// Deinitialization
	void Disconnect();

	// Status
	bool isHost();
	bool isClient();
	char* getStatusString();

	// Host/Port
	bool SetIP(const char* cIP);
	bool SetPORT(const char* cPort);
	const char* getIP();
	const char* getPORT();

	// Senders
	bool SendPacketBroadcast();
	bool SendPacketExplicit();
	bool SendChat(const char* message);
	bool SendSwitch(const char* vessel, const char* name, int state, bool guard, bool hold);
	bool SendDskyLight(const char* dsky, const char* name, bool state);
	bool SendDskyReg(const char* dsky, const char* name, const char* state);
	bool SendMJD();
	bool SendToggleSeats(bool bYN);
	bool SendFDAI(int type, VECTOR3 fdai);
	bool SendStateVector(const char* craft);
	bool SendTimeAccel(double accel);
	bool SendRhc(VECTOR3 rhc);
	bool SendThc(VECTOR3 thc);
	bool SendAca(VECTOR3 aca);
	bool SendTtca(VECTOR3 ttca);
	bool SendThruster(const char* name, int index, double value);
	bool SendRadar(double range, double rate, double light);
	bool SendCrossPointer(VECTOR3 left, VECTOR3 right);
	// Telemetry Senders
	bool SendTelemetry();

	// MFD Callback Registration
	void RegisterChatMessageCllbk(Callback callback) { onChatMessage = callback; }

	// Vessel
	void UpdateVessel(VESSEL* newVessel);
	VESSEL* getVessel();

	void SyncStateVector(const Multiplayer::StateVector& sv);
	void SetSIVBSeparated(bool separated) { SIVBSeparated = separated; }

	
private:
	Multiplayer();// Private constructor
	~Multiplayer();

	static enum ZeroMQStatus {
		DISCONNECTED,
		HOST,
		CLIENT
	};
	
	struct ZeroMQData {
		zmq::context_t* context;
		
		zmq::socket_t* socket_implicit;	// Implicit socket (Server Pub/Sub)
		zmq::socket_t* socket_explicit;	// Explicit socket (Client Req/Rep)

		Multiplayer::ZeroMQStatus status;

		std::vector<std::string> clients;

		bool useLAN;
	} ZMQData;

	std::string address;
	int port;

	// ZeroMQ Data
	std::vector<zmq::message_t> messages;
	long sentBytes = 0;
	
	double TimeOfSyncRequest = 1e100;

	// Flatbuffers
	flatbuffers::FlatBufferBuilder* builder;
	
	// Switch Sync
	double lastSendSwitchSimt;
	double sendSwitchInterval = 0.2;

	// Time Acceleration
	double lastTimeAccel = 1.0;

	// EMS Sync
	std::vector<int> emsDvs;
	double lastSendEMSSimt = 0.0;
	bool sendEMS = false;

	// Radar Sync
	std::vector<VECTOR3> radars;
	double lastSendRadarSimt = 0.0;
	bool sendRadar = false;

	// Cross Pointer Sync
	typedef struct crossPointer_t
	{
		VECTOR3 left;
		VECTOR3 right;
	};

	std::vector<crossPointer_t> crossPointers;
	double lastSendCrossPointerSimt = 0.0;
	bool sendCrossPointer = false;
	
	// FDAI Sync
	//std::vector<VECTOR3[3]> fdais;
	double lastSendFdaiSimt = 0.0;
	bool sendFDAI = false;

	// SIVB Separation
	bool SIVBSepTriggerrd = false;
	double SIVBSepTime = 0.0;
	double SIVBSepDuration = 5.0;
	bool SIVBSeparated = false;
	bool SIVBSepResync = false;

	// Switch Debounce
	std::string lastSwitch;
	int lastSwitchState;
	std::string lastRecvSwitch;
	double lastSwitchBlockTime;

	// MFD Callbacks
	Callback onChatMessage;

	// Connector
	MPConnector conn;
	MPDskyConnector csmDskyConn;
	MPConnector lemConn;
	MPDskyConnector lemDskyConn;

	// VESSEL
	Saturn* saturn;
	LEM* lem;
	Skylab* skylab;
	Crawler* crawler;
	OBJHANDLE planet;
	VESSEL* vessel;

	// STATE VECTOR SYNC
	std::vector<StateVector> lastStateVectors;
	std::vector<StateVector> stateVectors;
	std::vector<ThrustVector> thrustVectors;
	double lastSendSVSimt;
	double sendSVInterval = 0.2;

	// LOGGIN'
	FILEHANDLE mpLogFileClient;
	FILEHANDLE mpLogFileHost;
	void  LogClient(const char* message);
	void  LogHost(const char* message);
	bool debugVerbose;

	// FLATBUFFER HELPERS
	VECTOR3 Vec3_To_VECTOR3(const Net::Vec3* vec3);
	Net::Vec3 VECTOR3_To_Vec3(VECTOR3 vector3);
	MATRIX3 Mat3_To_MATRIX3(const Net::Mat3* mat3);
	Net::Mat3 MATRIX3_To_Mat3(MATRIX3 matrix3);

	// TELEMETRY SCHEDULING
	typedef struct TelemSchedule
	{
		Net::e_Telemetry type;
		float freq;
		double lastSent;
	};
	
	std::vector<TelemSchedule> telemSchedule;

};

#endif
