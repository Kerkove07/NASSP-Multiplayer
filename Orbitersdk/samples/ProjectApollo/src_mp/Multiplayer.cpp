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

#include "OrbiterSDK.h"

#include "math.h"
#include "windows.h"
#include "saturn.h"
#include "LEM.h"
#include "Crawler.h"
#include "../src_skylab/skylab.h"

#include "MPconnector.h"
#include "Multiplayer.h"
#include "MultiplayerPlugin.h"
#include "MPhelpers.h"

#include "flatbuffers/minireflect.h"

void MPopcDllFocusChanged(OBJHANDLE hGainsFocus, OBJHANDLE hLosesFocus)
{
	Multiplayer& mp = Multiplayer::GetInstance();
	mp.UpdateVessel(oapiGetVesselInterface(hGainsFocus));
}

void Multiplayer::UpdateVessel(VESSEL* newVessel)
{
	vessel = newVessel;
	VESSEL* currentVessel = NULL;
	
	if (!stricmp(vessel->GetClassName(), "ProjectApollo\\Saturn5") ||
		!stricmp(vessel->GetClassName(), "ProjectApollo/Saturn5") ||
		!stricmp(vessel->GetClassName(), "ProjectApollo\\Saturn1b") ||
		!stricmp(vessel->GetClassName(), "ProjectApollo/Saturn1b")) {
		saturn = (Saturn*)vessel;
		currentVessel = saturn;
	}
	else if (!stricmp(vessel->GetClassName(), "ProjectApollo\\Crawler") ||
		!stricmp(vessel->GetClassName(), "ProjectApollo/Crawler")) {
		crawler = (Crawler*)vessel;
		currentVessel = crawler;
	}
	else if (!stricmp(vessel->GetClassName(), "ProjectApollo\\LEM") ||
			!stricmp(vessel->GetClassName(), "ProjectApollo/LEM") ||
			!stricmp(vessel->GetClassName(),"ProjectApollo\\Sat5LMDSC")  ||
			!stricmp(vessel->GetClassName(),"ProjectApollo/Sat5LMDSC"))
	{
		lem = (LEM*)vessel;
		currentVessel = lem;
	}

	if (saturn)
	{
		conn.ConnectToVessel(saturn);
		csmDskyConn.ConnectToVessel(saturn);
	}

	if (lem)
	{
		lemConn.ConnectToVessel(lem);
		lemDskyConn.ConnectToVessel(lem);
	}
	
	return;
}

VESSEL* Multiplayer::getVessel()
{
	return vessel;
}

void Multiplayer::SyncStateVector(const Multiplayer::StateVector& sv)
{
	// Need to resync and clear after SIVB Separation.
	if (saturn->stage >= CSM_LEM_STAGE && !SIVBSepResync)
	{
		SendMJD();
		lastStateVectors.clear();
		stateVectors.clear();
		SIVBSepResync = true;
	}
	
	
	OBJHANDLE hVes = oapiGetVesselByName(const_cast<char*>(sv.name.c_str()));

	if (!hVes)
	{
		LogClient("Invalid Vessel Handle on SyncStateVector");
		return;
	}

	VESSEL* ves = oapiGetVesselInterface(hVes);

	if (!ves)
	{
		LogClient("Invalid Vessel Interface on SyncStateVector");
		return;
	}


	int match = -1;

	for (size_t i = 0; i < lastStateVectors.size(); i++)
	{
		if (lastStateVectors[i].name == sv.name)
		{
			match = static_cast<int>(i);
			break;
		}
	}

	if (match == -1)
	{
		return;
	}

	const StateVector& old = lastStateVectors[match];

	double dt = sv.mjd - old.mjd;

	// If the client Sim Time gets ahead of the Host, clear state vector info and resysnc clocks.
	if (dt <= 0.0)
	{
		LogClient("CLIENT LEADING: RESYNC");
		lastStateVectors.clear();
		SendMJD();
		return;
	}

	if (dt > 0.0 && ves)
	{		
		// Get Dt between last host and current host updates
		double targetDt = oapiGetSimTime() - sv.mjd;

		// Get Current Vessel Status
		VESSELSTATUS vs;
		ves->GetStatus(vs);

		char buf[128];
		oapiGetObjectName(vs.rbody, buf, 128);
		
		std::string namestr = ves->GetName();
		
		// ROTATION - Interp Time
		double t = (oapiGetSimTime() - sv.mjd) / dt;
		t = max(0.0, min(2.0, t));

		// Rotation Error
		double angle;
		VECTOR3 delta = MP_Helpers::ToRotVec(mul(MP_Helpers::Transpose(old.rot), sv.rot), angle);

		// Set Rotation
		ves->SetRotationMatrix(mul(old.rot, MP_Helpers::FromRotVec(delta * t)));
		ves->SetAngularVel(old.avel + (sv.avel - old.avel) * t);

		// POSITION - Predict where the remote vessel should be positioned now.
		VECTOR3 hostAccel = (sv.vel - old.vel) / dt;

		VECTOR3 targetPos =
			sv.pos +
			sv.vel * targetDt +
			hostAccel * (0.5 * targetDt * targetDt);

		VECTOR3 targetVel =
			sv.vel + hostAccel * targetDt;


		// Current position & velocity
		VECTOR3 currentPos;
		VECTOR3 currentVel;

		ves->GetRelativePos(vs.rbody, currentPos);
		ves->GetRelativeVel(vs.rbody, currentVel);


		// Position error.
		VECTOR3 posError = targetPos - currentPos;
		VECTOR3 velError = targetVel - currentVel;

		// Host acceleration feed-forward + PD correction
		const double positionGain = 2.0;
		const double velocityGain = 2.0;

		// Forces Orbiter is already applying (local frame).
		VECTOR3 F, natural = _V(0, 0, 0);
		if (ves->GetWeightVector(F)) natural += F;
		if (ves->GetThrustVector(F)) natural += F;
		if (ves->GetLiftVector(F))   natural += F;
		if (ves->GetDragVector(F))   natural += F;

		// Get Global Rotation Matrix
		MATRIX3 R;
		ves->GetRotationMatrix(R);

		// Calc natural acceleration (Existing client accel before correction)
		VECTOR3 naturalAccel = mul(R, natural) / ves->GetMass();

		// Calc acceleration (Subtract client's existing forces - this was causing overshoot)
		VECTOR3 accel = (hostAccel - naturalAccel)
			+ posError * positionGain
			+ velError * velocityGain;

		// AddForce takes LOCAL vessel coordinates, so rotate global -> local
		VECTOR3 force = accel * ves->GetMass();
		VECTOR3 localForce = tmul(R, force);  // transpose = global -> local

		ves->AddForce(localForce, _V(0, 0, 0));
	}
}

/*
void Multiplayer::ApplyThrustVectors()
{
	for (size_t i = 0; i < thrustVectors.size(); i++)
	{
		const ThrustVector& tv = thrustVectors[i];
		OBJHANDLE hVes = oapiGetVesselByName(const_cast<char*>(tv.name.c_str()));
		if (!hVes)
		{
			LogClient("Invalid Vessel Handle on ApplyThrustVector");
			return;
		}
		VESSEL* ves = oapiGetVesselInterface(hVes);
		if (!ves)
		{
			LogClient("Invalid Vessel Interface on ApplyThrustVector");
			return;
		}

		ves->AddForce(tv.tvec, _V(0, 0, 0));
	}
}
*/

Multiplayer::Multiplayer()
{	
	ZMQData.context = nullptr;
	ZMQData.socket_implicit = nullptr;
	ZMQData.socket_explicit = nullptr;
	ZMQData.status = ZeroMQStatus::DISCONNECTED;
	ZMQData.useLAN = false;

	builder = new flatbuffers::FlatBufferBuilder(1024);

	saturn = NULL;
	lem = NULL;
	crawler = NULL;
	planet = NULL;
	vessel = NULL;
	skylab = NULL;

	address = "localhost";
	port = 5555;

	conn = MPConnector(this);
	lemConn = MPConnector(this);

	debugVerbose = false;
}	

Multiplayer& Multiplayer::GetInstance()
{
	static Multiplayer instance;
	return instance;
}

const char* Multiplayer::Host()
{
	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		return "Already Hosting";
	}

	// Build the address string
	char iAddr[128];
	sprintf(iAddr, "tcp://%s:%d", "0.0.0.0", port);

	char eAddr[128];
	sprintf(eAddr, "tcp://%s:%d", "0.0.0.0", port + 1);

	// Init Context
	ZMQData.context = new zmq::context_t(1);
		
	if (ZMQData.useLAN)
	{
		// Init Implicit socket - LAN (Pub(Host) -> Sub(Client))
		ZMQData.socket_implicit = new zmq::socket_t(*ZMQData.context, zmq::socket_type::pub);
		// Init Explicit socket - LAN (Router(Host) <-> Dealer(Client)
		ZMQData.socket_explicit = new zmq::socket_t(*ZMQData.context, zmq::socket_type::router);

		// High Water Mark
		ZMQData.socket_implicit->set(zmq::sockopt::sndhwm, 100);

		// Bind sockets (LAN Only)
		ZMQData.socket_implicit->bind(iAddr);
		ZMQData.socket_explicit->bind(eAddr);
	}

	else
	{
		// Init Implicit socket - WAN Proxy (Pub(Host) -> XSub/XPub(Proxy) -> Sub(Client))
		ZMQData.socket_implicit = new zmq::socket_t(*ZMQData.context, zmq::socket_type::pub);
		// Init Explicit socket - WAN Proxy (Dealer(Host) <> Router/Router(Proxy) <-> Dealer(Client))
		ZMQData.socket_explicit = new zmq::socket_t(*ZMQData.context, zmq::socket_type::dealer);
		
		sprintf(iAddr, "tcp://%s:%d", address.c_str(), port);
		sprintf(eAddr, "tcp://%s:%d", address.c_str(), port + 2);

		// High Water Mark
		ZMQData.socket_implicit->set(zmq::sockopt::sndhwm, 30);

		ZMQData.socket_implicit->connect(iAddr);
		ZMQData.socket_explicit->connect(eAddr);
	}
	
	oapiDebugString("Listening for connections...");
	
	ZMQData.status = ZeroMQStatus::HOST;

	conn.SetIsClient(false);
	csmDskyConn.SetIsHosting(true);
	lemConn.SetIsClient(false);
	lemDskyConn.SetIsHosting(true);

	mpLogFileHost = oapiOpenFile("MultiplayerHost.log", FILE_OUT);

	SendChat("");

	return "Hosting Session";
}

const char* Multiplayer::Join()
{
	if (ZMQData.status == ZeroMQStatus::CLIENT)
	{
		return "Already Joined";
	}

	// Build the address string
	char iAddr[128];
	sprintf(iAddr, "tcp://%s:%d", address.c_str(), port);

	char eAddr[128];
	sprintf(eAddr, "tcp://%s:%d", address.c_str(), port + 1);

	if (!ZMQData.useLAN)
	{
		sprintf(iAddr, "tcp://%s:%d", address.c_str(), port + 1);
		sprintf(eAddr, "tcp://%s:%d", address.c_str(), port + 3);
	}

	// Init Context
	ZMQData.context = new zmq::context_t(1);

	// Init Implicit socket (Pub(Host) -> Sub(Client))
	oapiDebugString("Connecting to host...");
	ZMQData.socket_implicit = new zmq::socket_t(*ZMQData.context, zmq::socket_type::sub);

	// High Water Mark
	ZMQData.socket_implicit->set(zmq::sockopt::rcvhwm, 30);

	// Init Explicit socket (Host(Router) <-> Dealer(Client))
	ZMQData.socket_explicit = new zmq::socket_t(*ZMQData.context, zmq::socket_type::dealer);

	// Bind sockets
	ZMQData.socket_implicit->connect(iAddr);
	ZMQData.socket_explicit->connect(eAddr);

	// Subscribe to all messages
	ZMQData.socket_implicit->set(zmq::sockopt::subscribe, "");
	
	ZMQData.status = ZeroMQStatus::CLIENT;

	conn.SetIsClient(true);
	lemConn.SetIsClient(true);

	TimeOfSyncRequest = oapiGetSimTime() + 1.0;

	mpLogFileClient = oapiOpenFile("MultiplayerClient.log", FILE_OUT);

	SendChat("");

	return "Joined Session";
}

void Multiplayer::ToggleLAN()
{
	if (!ZMQData.useLAN)
	{
		ZMQData.useLAN = true;
	}
	else
	{
		ZMQData.useLAN = false;
	}
}

void Multiplayer::Update(double simt, double simdt, double mjd)
{
	// CHECK VESSELS
	if (!saturn || !lem)
		{
		for (DWORD i = 0; i < oapiGetVesselCount(); i++)
		{
			VESSEL* v = oapiGetVesselInterface(oapiGetVesselByIndex(i));
			if (v)
			{
				UpdateVessel(v);
			}		
		}
	}
	
	// MULTIPLAYER
	if (isHost())
	{
		while (true)
		{
			// RECEIVE MESSAGES
			bool received = ReceiveExplicit();
			/*if (received && (strcmp(lastSent, recvBuffer) != 0))
			{
				HandleASCIIMessage();
			}*/

			if (!received) break; 
			
			HandleMessage();
		}

		
		// SYNC STATE VECTORS
		if (simt - lastSendSVSimt >= sendSVInterval * oapiGetTimeAcceleration())
		{
			// Send State Vector for all vessels)
			for (DWORD i = 0; i < oapiGetVesselCount(); i++)
			{
				VESSEL* v = oapiGetVesselInterface(oapiGetVesselByIndex(i));

				if (v)
				{
					SendStateVector(v->GetName());
				}
			}
			lastSendSVSimt = simt;
		}

		// SYNC TIME ACCELERATION
		double TimeAccel = oapiGetTimeAcceleration();
		if (TimeAccel != lastTimeAccel)
		{
			SendTimeAccel(TimeAccel);
			lastTimeAccel = TimeAccel;
			SendMJD();
		}
		
		// SYNC EMS DV DISPLAY
		if (oapiGetSimTime() >= lastSendEMSSimt + 0.2)
		{
			if (emsDvs.size())
			{
				SendSwitch("SATURN", "EMSDvDisplay", emsDvs.front(), 0, 0);
				sendEMS = true;
				lastSendEMSSimt = oapiGetSimTime();
				emsDvs.clear();
			}
		}

		// SYNC LEM RADAR DISPLAY
		if (oapiGetSimTime() >= lastSendRadarSimt + 0.2)
		{
			if (radars.size())
			{
				SendRadar(radars.front().x, radars.front().y, radars.front().z);
				sendRadar = true;
				lastSendRadarSimt = oapiGetSimTime();
				radars.clear();
			}
		}

		// SYNC LEM CROSSPOINTER DISPLAY
		if (oapiGetSimTime() >= lastSendCrossPointerSimt + 0.2)
		{
			if (crossPointers.size())
			{
				SendCrossPointer(crossPointers.front().left, crossPointers.front().right);
				sendCrossPointer = true;
				lastSendCrossPointerSimt = oapiGetSimTime();
				crossPointers.clear();
			}
		}

		// SEND TELEMETRY TO MCC
		SendTelemetry();
	}

	if (isClient())
	{
		// CLEINT RECEIVE MESSAGES
		while (true)
		{
			bool received = ReceiveBroadcast();
			/*if (received && (strcmp(lastSent, recvBuffer) != 0))
			{
				HandleASCIIMessage();
			}*/

			if (!received) break;
			
			HandleMessage();
		}
		while (true)
		{
			bool received = ReceiveExplicit();
			/*if (received && (strcmp(lastSent, recvBuffer) != 0))
			{
				// Do something with the received message (ACK)
			}*/
			if (!received) break;

			HandleMessage();
		}

		// TIME SYNC REQUEST
		if (oapiGetSimTime() >= TimeOfSyncRequest)
		{
			SendMJD();
			TimeOfSyncRequest = 1e100;
		}

		// APPLY STATE VECTORS
		for (size_t i = 0; i < stateVectors.size(); i++)
		{
			SyncStateVector(stateVectors.at(i));
		}
	}
	
	// Check for switch state changes (SATURN)
	if (conn.switchStatuses.size() > 0)
	{
		if (ZMQData.status != DISCONNECTED /* && simt - lastSendSwitchSimt >= sendSwitchInterval*/)
		{
			SendSwitch("SATURN", conn.switchStatuses.at(0).name,
				conn.switchStatuses.at(0).state,
				conn.switchStatuses.at(0).guard,
				conn.switchStatuses.at(0).hold);

			lastSendSwitchSimt = simt;

			conn.switchStatuses.erase(conn.switchStatuses.begin());
		}

		if (ZMQData.status == DISCONNECTED)
		{
			conn.switchStatuses.erase(conn.switchStatuses.begin());
		}
	}

	// Check for switch state changes (LEM)
	if (lemConn.switchStatuses.size() > 0)
	{
		if (ZMQData.status != DISCONNECTED /* && simt - lastSendSwitchSimt >= sendSwitchInterval*/)
		{
			SendSwitch("LEM", lemConn.switchStatuses.at(0).name,
				lemConn.switchStatuses.at(0).state,
				lemConn.switchStatuses.at(0).guard,
				lemConn.switchStatuses.at(0).hold);

			lastSendSwitchSimt = simt;

			lemConn.switchStatuses.erase(lemConn.switchStatuses.begin());
		}

		if (ZMQData.status == DISCONNECTED)
		{
			lemConn.switchStatuses.erase(lemConn.switchStatuses.begin());
		}
	}

	// Check for DSKY state changes
	if (csmDskyConn.dskyChanges.size() > 0)
	{
		MPDskyConnector::MPDskyChange csmChange = csmDskyConn.dskyChanges.at(0);
		
		if (oapiGetTimeAcceleration() <= 1.0)
		{
			if (!strcmp(csmChange.cState, ""))
				SendDskyLight("CSM", csmChange.name, csmChange.state);
			else
				SendDskyReg("CSM", csmChange.name, csmChange.cState);
		}
		csmDskyConn.dskyChanges.erase(csmDskyConn.dskyChanges.begin());
	}

	if (lemDskyConn.dskyChanges.size() > 0)
	{
		MPDskyConnector::MPDskyChange lemChange = lemDskyConn.dskyChanges.at(0);

		if (oapiGetTimeAcceleration() <= 1.0)
		{
			if (!strcmp(lemChange.cState, ""))
				SendDskyLight("LEM", lemChange.name, lemChange.state);
			else
				SendDskyReg("LEM", lemChange.name, lemChange.cState);
		}
		lemDskyConn.dskyChanges.erase(lemDskyConn.dskyChanges.begin());
	}


}

void Multiplayer::UpdatePost(double simt, double simdt, double mjd)
{
	/*if (isClient())
	{
		for (size_t i = stateVectors.size(); i > 0;)
		{
			i--;
			SyncStateVector(stateVectors.at(i));
		}

		stateVectors.clear();
	}*/
}

void Multiplayer::Broadcast(uint8_t* buf, size_t size)
{
	if (ZMQData.status == ZeroMQStatus::HOST && ZMQData.socket_implicit != nullptr) 
	{
		zmq::message_t zmqMessage(buf, size);
		try {
			ZMQData.socket_implicit->send(zmqMessage, zmq::send_flags::dontwait);

			sentBytes += size;

			flatbuffers::Verifier verifier(buf, size);
			if (!Net::VerifyNetPacketBuffer(verifier)) {
				LogHost("INVALID FLATBUFFER");
				return;
			}

			if (debugVerbose)
				LogHost(flatbuffers::FlatBufferToString(buf, Net::NetPacketTypeTable(), false).c_str());
		}
		catch (const zmq::error_t& e) {
			if (e.num() != EAGAIN)
			{
				char buf[100];
				sprintf(buf, "ZeroMQ send error: %s", e.what());
				oapiDebugString(buf);
				LogHost(buf);
			}
		}
	}
}

bool Multiplayer::ReceiveBroadcast()
{
	if (ZMQData.status == ZeroMQStatus::CLIENT && ZMQData.socket_implicit != nullptr)
	{
		try {
			zmq::message_t zmqMessage;

			// Receive published message from host
			zmq::recv_result_t result = ZMQData.socket_implicit->recv(zmqMessage, zmq::recv_flags::dontwait);

			// Checks for valid message and non-empty message
			if (!result.has_value()) return false;
			if (zmqMessage.size() == 0) return false;

			// Copy to message stack
			messages.push_back(std::move(zmqMessage));
			return true;
		}

		catch (const zmq::error_t& e) {
			if (e.num() != EAGAIN)
			{
				char buf[100];
				sprintf(buf, "ZeroMQ receive error: %s", e.what());
				oapiDebugString(buf);
			}
		}
	}
	return false;
}

bool Multiplayer::SendExplicit(uint8_t* buf, size_t size)
{
	if (ZMQData.socket_explicit != nullptr)
	{
		zmq::message_t zmqMessage(buf, size);
		try {
			if (ZMQData.status == ZeroMQStatus::HOST && ZMQData.useLAN)
			{
				for (const std::string client : ZMQData.clients)
				{
					// Routing identity frame
					zmq::send_result_t idResult =
						ZMQData.socket_explicit->send(
							zmq::buffer(client),
							zmq::send_flags::sndmore | zmq::send_flags::dontwait
						);

					if (!idResult.has_value())
						continue;

					// Message frame
					zmq::send_result_t result =
						ZMQData.socket_explicit->send(
							zmqMessage,
							zmq::send_flags::dontwait
						);

					if (result.has_value())
						sentBytes += (size + client.size());
				}		
			}
			
			else 
			{
				ZMQData.socket_explicit->send(zmqMessage, zmq::send_flags::dontwait);
				sentBytes += size;
			}

			if (ZMQData.status == ZeroMQStatus::HOST)
			{
				flatbuffers::Verifier verifier(buf, size);
				if (!Net::VerifyNetPacketBuffer(verifier)) {
					LogHost("INVALID FLATBUFFER");
					return false;
				}
				//LogHost(flatbuffers::FlatBufferToString(buf, Net::NetPacketTypeTable(), false).c_str());
			}
			else if (ZMQData.status == ZeroMQStatus::CLIENT)
			{
				flatbuffers::Verifier verifier(buf, size);
				if (!Net::VerifyNetPacketBuffer(verifier)) {
					LogClient("INVALID FLATBUFFER");
					return false;
				}
				//LogClient(flatbuffers::FlatBufferToString(buf, Net::NetPacketTypeTable(), false).c_str()); 
			}
		}

		catch (const zmq::error_t& e) {
			if (e.num() != EAGAIN)
			{
				char buf[100];
				sprintf(buf, "ZeroMQ send error: %s", e.what());
				oapiDebugString(buf);
				if (ZMQData.status == ZeroMQStatus::HOST)
					LogHost(buf);
				else if (ZMQData.status == ZeroMQStatus::CLIENT)
					LogClient(buf);
			}
		}
	}

	return false;
}

bool Multiplayer::ReceiveExplicit()
{
	if (ZMQData.socket_explicit != nullptr)
	{
		zmq::message_t zmqId;
		zmq::message_t zmqMessage;
		std::string buffer;

		zmq::recv_buffer_result_t result;

		try
		{
			// LAN Router Receive	
			if (ZMQData.status == ZeroMQStatus::HOST && ZMQData.useLAN)
			{
				// Receive identity frame (nonblocking)
				zmq::message_t zmqId;

				zmq::recv_result_t id =
					ZMQData.socket_explicit->recv(
						zmqId,
						zmq::recv_flags::dontwait
					);

				if (!id.has_value())
					return false;

				// Check for remaining frames
				if (!ZMQData.socket_explicit->get(zmq::sockopt::rcvmore))
					return false;

				// Receive message frame.
				// This is part of the same multipart message.
				zmq::message_t zmqMessage;

				zmq::recv_result_t result =
					ZMQData.socket_explicit->recv(
						zmqMessage,
						zmq::recv_flags::none
					);

				if (!result.has_value())
					return false;

				// Extract client routing identity
				std::string clientId(
					static_cast<char*>(zmqId.data()),
					zmqId.size()
				);

				// Register client if new
				if (std::find(
					ZMQData.clients.begin(),
					ZMQData.clients.end(),
					clientId
				) == ZMQData.clients.end())
				{
					ZMQData.clients.push_back(clientId);
				}

				// Store received message if needed
				if (zmqMessage.size() > 0)
					messages.push_back(std::move(zmqMessage));
			}
			else
			{
				// Normal DEALER receive
				zmq::recv_result_t result =
					ZMQData.socket_explicit->recv(
						zmqMessage,
						zmq::recv_flags::dontwait
					);

				if (!result.has_value())
					return false;

				if (zmqMessage.size() == 0)
					return false;

				messages.push_back(std::move(zmqMessage));
			}

			return true;
		}
		catch (const zmq::error_t& e)
		{
			if (e.num() != EAGAIN)
			{
				char buf[100];
				sprintf(buf, "ZeroMQ receive error: %s", e.what());
			}

			return false;
		}
	}
	
	return false;
}

void Multiplayer::HandleMessage()
{
	if (!messages.size()) return;

	// Get message data
	const uint8_t* buf = static_cast<const uint8_t*>(messages.front().data());
	size_t size = messages.front().size();

	// Check validity
	flatbuffers::Verifier verifier(buf, size);

	if (Net::VerifyNetPacketBuffer(verifier))
	{
		const Net::NetPacket* packet = Net::GetNetPacket(buf);

		switch (packet->data_type())
		{
			case Net::NetData_Chat:
				HandleChatMessage(packet->data_as_Chat());
				break;
			case Net::NetData_Switch:
				HandleSwitchMessage(packet->data_as_Switch());
				break;
			case Net::NetData_DskyLight:
				HandleDskyLightMessage(packet->data_as_DskyLight());
				break;
			case Net::NetData_DskyRegister:
				HandleDskyRegMessage(packet->data_as_DskyRegister());
				break;
			case Net::NetData_MJD:
				HandleMJDMessage(packet->data_as_MJD());
				break;
			case Net::NetData_ToggleSeats:
				HandleSeatMessage(packet->data_as_ToggleSeats());
				break;
			case Net::NetData_FDAI:
				HandleFdaiMessage(packet->data_as_FDAI());
				break;
			case Net::NetData_StateVector:
				HandleStateVectorMessage(packet->data_as_StateVector());
				break;
			case Net::NetData_TimeAccel:
				HandleTimeAccelMessage(packet->data_as_TimeAccel());
				break;
			case Net::NetData_HandController:
				HandleHandCtrlMessage(packet->data_as_HandController());
				break;
			case Net::NetData_Thruster:
				HandleThrusterMessage(packet->data_as_Thruster());
				break;
			case Net::NetData_Radar:
				HandleRadarMessage(packet->data_as_Radar());
				break;
			case Net::NetData_XPointer:
				HandleCrossPointerMessage(packet->data_as_XPointer());
				break;
			case Net::NetData_TelemReq:
				HandleTelemReq(packet->data_as_TelemReq());
				break;
			default:
				if (ZMQData.status == ZeroMQStatus::HOST)
					LogHost("PACKET DATATYPE INCORRECT");
				else if (ZMQData.status == ZeroMQStatus::CLIENT)
					LogClient("PACKET DATATYPE INCORRECT");
				break;

		}
	}
	else
	{
		if (ZMQData.status == ZeroMQStatus::HOST)
			LogHost("RECEIVED INVALID PACKET");
		else if (ZMQData.status == ZeroMQStatus::CLIENT)
			LogClient("RECEIVED INVALID PACKET");
	}

	messages.erase(messages.begin());
}

void Multiplayer::HandleChatMessage(const Net::Chat* chat)
{
	onChatMessage(chat->message()->c_str());
}

void Multiplayer::HandleSwitchMessage(const Net::Switch* sw)
{
	// DEBOUNCE
	lastRecvSwitch = sw->name()->str();
	lastSwitchBlockTime = oapiGetSimTime() + 0.1;
	
	// HOST SIDE
	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		if (lastSwitch == sw->name()->str() && lastSwitchState == sw->state())
		{
			return;
		}

		SendSwitch(sw->vessel()->c_str(), sw->name()->c_str(), sw->state(), sw->guard(), sw->hold());
	}

	if (sw->vessel()->str() == "SATURN")
	{
		conn.SetState((char*)sw->name()->c_str(), sw->state(), sw->guard(), sw->hold());
	}
	else if (sw->vessel()->str() == "LEM")
	{
		lemConn.SetState((char*)sw->name()->c_str(), sw->state(), sw->guard(), sw->hold());
	}
}

void Multiplayer::HandleDskyLightMessage(const Net::DskyLight* light)
{
	if (light->dsky()->str() == "CSM")
	{
		csmDskyConn.SetState((char*)light->name()->c_str(), light->state());
	}
	else if (light->dsky()->str() == "LEM")
	{
		lemDskyConn.SetState((char*)light->name()->c_str(), light->state());
	}
}

void Multiplayer::HandleDskyRegMessage(const Net::DskyRegister* reg)
{
	if (reg->dsky()->str() == "CSM")
	{
		csmDskyConn.SetState((char*)reg->name()->c_str(), (char*)reg->state()->c_str());
	}
	else if (reg->dsky()->str() == "LEM")
	{
		lemDskyConn.SetState((char*)reg->name()->c_str(), (char*)reg->state()->c_str());
	}
}

void Multiplayer::HandleMJDMessage(const Net::MJD* mjd)
{
	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		SendMJD();
		return;
	}
	
	double mjdNew = mjd->mjd();
	oapiSetSimMJD(mjdNew);
	conn.SyncMissionTime();
	lemConn.SyncMissionTime();
}

void Multiplayer::HandleSeatMessage(const Net::ToggleSeats* seat)
{
	bool state = seat->state();
	//conn.SetVCState(state);
}

void Multiplayer::HandleFdaiMessage(const Net::FDAI* fdai)
{	
	// CSM FDAI
	if (fdai->type() < 6)
		conn.SyncFDAI(fdai->type(), Vec3_To_VECTOR3(fdai->value()));
	// LEM FDAI
	else
		lemConn.SyncFDAI(fdai->type(), Vec3_To_VECTOR3(fdai->value()));
}

void Multiplayer::HandleStateVectorMessage(const Net::StateVector* sv)
{
	if (!SIVBSeparated)
		return;
	
	// Remove whitespace from rbody
	if (!sv->rbody()->str().empty() && sv->rbody()->str().front() == ' ')
		sv->rbody()->str().erase(0, 1);

	// Erase the last state vector from the list
	for (size_t i = 0; i < lastStateVectors.size(); i++)
	{
		StateVector& lsv = lastStateVectors.at(i);
		if (lsv.name == sv->vessel()->str())
		{
			lastStateVectors.erase(lastStateVectors.begin() + i);
		}
	}

	// Add state vector to the list
	for (size_t i = 0; i < stateVectors.size(); i++)
	{
		if (stateVectors[i].name == sv->vessel()->str())
		{
			lastStateVectors.push_back(stateVectors.at(i));
			stateVectors.erase(stateVectors.begin() + i);
		}
	}

	StateVector temp;
	temp.name = sv->vessel()->str();
	temp.mjd = sv->simt();
	temp.rbody = sv->rbody()->str();
	temp.pos = Vec3_To_VECTOR3(sv->pos());
	temp.vel = Vec3_To_VECTOR3(sv->vel());
	temp.rot = Mat3_To_MATRIX3(sv->rot());
	temp.avel = Vec3_To_VECTOR3(sv->avel());
	temp.tvec = Vec3_To_VECTOR3(sv->tvec());

	stateVectors.push_back(temp);
}

void Multiplayer::HandleTimeAccelMessage(const Net::TimeAccel* ta)
{
	double timeAccel = ta->time_acc();
	oapiSetTimeAcceleration(timeAccel);
	//oapiDebugString("Time Acceleration Changed");
}

void Multiplayer::HandleHandCtrlMessage(const Net::HandController* hc)
{
	switch (hc->type())
	{
		case Net::e_HandController_rhc:
			conn.SendRhc(Vec3_To_VECTOR3(hc->value()));
			break;
		case Net::e_HandController_thc:
			conn.SendThc(Vec3_To_VECTOR3(hc->value()));
			break;
		case Net::e_HandController_aca:
			lemConn.SendAca(Vec3_To_VECTOR3(hc->value()));
			break;
		case Net::e_HandController_ttca:
			lemConn.SendTtca(Vec3_To_VECTOR3(hc->value()));
			break;
		default:
			break;
	}
}

void Multiplayer::HandleThrusterMessage(const Net::Thruster* th)
{
	if (th->thruster()->str() == "th_rcs" || th->thruster()->str() == "th_dust" || th->thruster()->str() == "th_hover")
		lemConn.SendThruster(th->thruster()->c_str(), th->index(), th->value());
	else
		conn.SendThruster(th->thruster()->c_str(), th->index(), th->value());
}

void Multiplayer::HandleRadarMessage(const Net::Radar* rad)
{
	ConnectorMessage cm;
	cm.destination = MP_PANEL_INTERFACE;
	cm.messageType = MP_PanelConnector::MP_PANEL_SET_RADAR;
	cm.val1.dValue = rad->range();
	cm.val2.dValue = rad->rate();
	cm.val3.dValue = rad->light();
	lemConn.SendMessage(cm);
}

void Multiplayer::HandleCrossPointerMessage(const Net::XPointer* xp)
{
	VECTOR3 left = Vec3_To_VECTOR3(xp->left());
	VECTOR3 right = Vec3_To_VECTOR3(xp->right());

	ConnectorMessage cm;
	cm.destination = MP_PANEL_INTERFACE;
	cm.messageType = MP_PanelConnector::MP_PANEL_SET_CROSSPOINTER;
	cm.val1.vValue = left;
	cm.val2.vValue = right;
	lemConn.SendMessage(cm);
}

void Multiplayer::HandleTelemReq(const Net::TelemReq* tr)
{
	TelemSchedule ts;

	ts.type = tr->type();
	ts.freq = tr->freq();
	ts.lastSent = 0.0;

	for (size_t i = 0; i < telemSchedule.size(); i++)
	{
		if (telemSchedule.at(i).type == ts.type)
			telemSchedule.erase(telemSchedule.begin()+i);

		
	}

	if (ts.freq != 0)
		telemSchedule.push_back(ts);
}

void Multiplayer::Disconnect()
{
	conn.SetIsClient(false);
	
	if (ZMQData.socket_implicit != nullptr) {
		ZMQData.socket_implicit->close();
		delete ZMQData.socket_implicit;
		ZMQData.socket_implicit = nullptr;
	}

	if (ZMQData.socket_explicit != nullptr) {
		ZMQData.socket_explicit->close();
		delete ZMQData.socket_explicit;
		ZMQData.socket_explicit = nullptr;
	}

	if (ZMQData.context != nullptr) {
		ZMQData.context->close();
		delete ZMQData.context;
		ZMQData.context = nullptr;
	}
	
	ZMQData.status = ZeroMQStatus::DISCONNECTED;

	oapiDebugString("Disconnected");
}

Multiplayer::~Multiplayer()
{
	Disconnect();
	oapiCloseFile(mpLogFileClient, FILE_OUT);
	oapiCloseFile(mpLogFileHost, FILE_OUT);
	delete builder;
}

void Multiplayer::LogClient(const char* message)
{
	std::string buf = "[CLIENT " + std::to_string(oapiGetSimTime()) + "] ";
	buf += message;

	if (mpLogFileClient) {
		oapiWriteLine(mpLogFileClient, const_cast<char*>(buf.c_str()));
	}
}

void Multiplayer::LogHost(const char* message)
{
	std::string buf = "[HOST " + std::to_string(oapiGetSimTime()) + "] ";
	buf += message;

	if (mpLogFileHost) {
		oapiWriteLine(mpLogFileHost, const_cast<char*>(buf.c_str()));
	}
}

VECTOR3 Multiplayer::Vec3_To_VECTOR3(const Net::Vec3* vec3)
{
	VECTOR3 result;
	result.x = vec3->x();
	result.y = vec3->y();
	result.z = vec3->z();
	return result;
}

Net::Vec3 Multiplayer::VECTOR3_To_Vec3(VECTOR3 vector3)
{
	Net::Vec3 result = { vector3.x, vector3.y, vector3.z };
	return result;
}

MATRIX3 Multiplayer::Mat3_To_MATRIX3(const Net::Mat3* mat3)
{
	MATRIX3 result;

	result.m11 = mat3->m11();
	result.m12 = mat3->m12();
	result.m13 = mat3->m13();
	result.m21 = mat3->m21();
	result.m22 = mat3->m22();
	result.m23 = mat3->m23();
	result.m31 = mat3->m31();
	result.m32 = mat3->m32();
	result.m33 = mat3->m33();

	return result;
}

Net::Mat3 Multiplayer::MATRIX3_To_Mat3(MATRIX3 matrix3)
{
	Net::Mat3 result = { 
		matrix3.m11,
		matrix3.m12,
		matrix3.m13,
		matrix3.m21,
		matrix3.m22,
		matrix3.m23,
		matrix3.m31,
		matrix3.m32,
		matrix3.m33
	};
	
	return result;
}

bool Multiplayer::isHost()
{
	if (ZMQData.status == ZeroMQStatus::HOST) {
		return true;
	}
	
	return false;
}

bool Multiplayer::isClient()
{
	if (ZMQData.status == ZeroMQStatus::CLIENT) {
		return true;
	}
	
	return false;
}

char* Multiplayer::getStatusString()
{
	std::string statusStr;
	
	if (ZMQData.status == ZeroMQStatus::HOST) {
		statusStr = "Hosting";
	}
	else if (ZMQData.status == ZeroMQStatus::CLIENT) {
		statusStr = "Client";
	}
	else if (ZMQData.status == ZeroMQStatus::DISCONNECTED) {
		statusStr = "Disconnected";
	}
	else
		statusStr = "Idle";

	if (ZMQData.useLAN) {
		statusStr += " (LAN)";
	}
	else {
		statusStr += " (WAN)";
	}

	return const_cast<char*>(statusStr.c_str());
}

bool Multiplayer::SetIP(const char* cIP)
{
	address = cIP;
	return true;
}

bool Multiplayer::SetPORT(const char* cPort)
{
	port = stoi(cPort);
	return true;
}

const char* Multiplayer::getIP()
{
	char cIp[32];
	strcpy(cIp, address.c_str());
	return cIp;
}

const char* Multiplayer::getPORT()
{
	char cPort[32];
	strcpy(cPort, std::to_string(port).c_str());
	return cPort;
}

bool Multiplayer::SendPacketBroadcast()
{
	if (!ZMQData.status == ZeroMQStatus::HOST)
		return false;

	Broadcast(builder->GetBufferPointer(), builder->GetSize());
	builder->Clear();
	return true;
}

bool Multiplayer::SendPacketExplicit()
{
	SendExplicit(builder->GetBufferPointer(), builder->GetSize());
	builder->Clear();
	return true;
}

bool Multiplayer::SendChat(const char* message)
{
	flatbuffers::Offset<flatbuffers::String> from = builder->CreateString("Sender");
	flatbuffers::Offset<flatbuffers::String> to = builder->CreateString("Receiver");
	flatbuffers::Offset<flatbuffers::String> msg = builder->CreateString(message);

	flatbuffers::Offset<Net::Chat> chat = Net::CreateChat(*builder, from, to, msg);
	flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_Chat, chat.Union());
	builder->Finish(packet);

	if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
		LogHost("SEND CHAT");
	
	SendPacketExplicit();
	return true;
}

bool Multiplayer::SendSwitch(const char* vessel, const char* name, int state, bool guard, bool hold)
{
	// DEBOUNCE (CLIENT)
	if (ZMQData.status == ZeroMQStatus::CLIENT && !strcmp(lastRecvSwitch.c_str(), name) && oapiGetSimTime() < lastSwitchBlockTime)
	{
		return false;
	}

	lastSwitch = name;
	lastSwitchState = state;

	// Control the sending of EMSDvDisplay messages to avoid flooding the network with too many messages
	if (!strcmp(name, "EMSDvDisplay"))
	{
		if (!sendEMS)
		{
			emsDvs.push_back(state);
			return true;
		}

		else
			sendEMS = false;
	}

	// hold off on sending any state vectors for a few seconds to allow the SIVB to separate and stabilize
	if (!strcmp(name, "CsmLvSepSwitch") && state == 1)
	{	
		if (!SIVBSepTriggerrd)
		{
			SIVBSepTime = oapiGetSimTime();
		}
		SIVBSepTriggerrd = true;
	}

	
	flatbuffers::Offset<flatbuffers::String> ves = builder->CreateString(vessel);
	flatbuffers::Offset<flatbuffers::String> nam = builder->CreateString(name);

	flatbuffers::Offset<Net::Switch> sw = Net::CreateSwitch(*builder, oapiGetSimTime(), ves, nam, state, guard, 1);
	flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_Switch, sw.Union());
	builder->Finish(packet);

	if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
		LogHost("SEND SWITCH");
	
	SendPacketExplicit();
	return true;
}

bool Multiplayer::SendDskyLight(const char* dsky, const char* name, bool state)
{
	if ((SIVBSepTriggerrd && oapiGetSimTime() < SIVBSepTime + SIVBSepDuration)) return false;

	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		flatbuffers::Offset<flatbuffers::String> dsk = builder->CreateString(dsky);
		flatbuffers::Offset<flatbuffers::String> nam = builder->CreateString(name);

		flatbuffers::Offset<Net::DskyLight> dskyLight = Net::CreateDskyLight(*builder, dsk, nam, state);
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_DskyLight, dskyLight.Union());
		builder->Finish(packet);

		if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
			LogHost("SEND DSKY LIGHT");
		
		SendPacketBroadcast();
		return true;
	}

	return false;
}

bool Multiplayer::SendDskyReg(const char* dsky,const char* name, const char* state)
{
	if ((SIVBSepTriggerrd && oapiGetSimTime() < SIVBSepTime + SIVBSepDuration)) return false;

	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		flatbuffers::Offset<flatbuffers::String> dsk = builder->CreateString(dsky);
		flatbuffers::Offset<flatbuffers::String> nam = builder->CreateString(name);
		flatbuffers::Offset<flatbuffers::String> sta = builder->CreateString(state);

		flatbuffers::Offset<Net::DskyRegister> dskyReg = Net::CreateDskyRegister(*builder, dsk, nam, sta);
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_DskyRegister, dskyReg.Union());
		builder->Finish(packet);

		if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
			LogHost("SEND DSKY REGISTER");
		
		SendPacketBroadcast();
		return true;
	}
	
	return false;
}

bool Multiplayer::SendMJD()
{
	// NOTE:  When Client Sends MJD, Server replies with their MJD and client syncs.
	
	flatbuffers::Offset<Net::MJD> mjd = Net::CreateMJD(*builder, oapiGetSimMJD());
	flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_MJD, mjd.Union());
	builder->Finish(packet);

	if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
		LogHost("SEND MJD");
	
	SendPacketExplicit();
	return true;
}

bool Multiplayer::SendToggleSeats(bool bYN)
{
	flatbuffers::Offset<Net::ToggleSeats> seats = Net::CreateToggleSeats(*builder, bYN);
	flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_ToggleSeats, seats.Union());
	builder->Finish(packet);

	if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
		LogHost("SEND SEATS");

	SendPacketExplicit();
	return true;
}

bool Multiplayer::SendFDAI(int type, VECTOR3 fdai)
{
	if ((SIVBSepTriggerrd && oapiGetSimTime() < SIVBSepTime + SIVBSepDuration)) return false;

	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		flatbuffers::Offset<Net::FDAI> FDAI = Net::CreateFDAI(*builder, type, &VECTOR3_To_Vec3(fdai));
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_FDAI, FDAI.Union());
		builder->Finish(packet);

		if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
			LogHost("SEND FDAI");

		SendPacketBroadcast();
		return true;
	}

	return false;
}

bool Multiplayer::SendStateVector(const char* craft)
{
	if ((SIVBSepTriggerrd && oapiGetSimTime() < SIVBSepTime + SIVBSepDuration)) return false;
	
	if (!strcmp(craft, "Floodlight") || !strcmp(craft, "MCC")) return false;
	
	StateVector sv;

	VESSEL* ves = oapiGetVesselInterface(oapiGetVesselByName(const_cast<char*>(craft)));
	
	if (!ves) return false;

	VESSELSTATUS vs;
	ves->GetStatus(vs);

	sv.name = craft;
	char buf[512];
	oapiGetObjectName(vs.rbody, buf, 128);
	sv.rbody = buf;
	oapiGetRelativePos(ves->GetHandle(), vs.rbody, &sv.pos);
	oapiGetRelativeVel(ves->GetHandle(), vs.rbody, &sv.vel);
	ves->GetRotationMatrix(sv.rot);
	ves->GetAngularVel(sv.avel);
	ves->GetThrustVector(sv.tvec);
	sv.mjd = oapiGetSimTime();

	flatbuffers::Offset<flatbuffers::String> nam = builder->CreateString(sv.name);
	flatbuffers::Offset<flatbuffers::String> rbo = builder->CreateString(sv.rbody);

	flatbuffers::Offset<Net::StateVector> stateVector = Net::CreateStateVector(
		*builder,
		oapiGetSimTime(),
		nam,
		rbo,
		&VECTOR3_To_Vec3(sv.pos),
		&VECTOR3_To_Vec3(sv.vel),
		&MATRIX3_To_Mat3(sv.rot),
		&VECTOR3_To_Vec3(sv.avel),
		&VECTOR3_To_Vec3(sv.tvec));

	flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_StateVector, stateVector.Union());
	builder->Finish(packet);

	if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
		LogHost("SEND STATE VECTOR");

	SendPacketBroadcast();
	return true;
}

bool Multiplayer::SendTimeAccel(double accel)
{
	flatbuffers::Offset<Net::TimeAccel> timeAccel = Net::CreateTimeAccel(*builder, accel);
	flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_TimeAccel, timeAccel.Union());
	builder->Finish(packet);

	if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
		LogHost("SEND TIME ACCEL");

	SendPacketExplicit();
	return true;
}

bool Multiplayer::SendRhc(VECTOR3 rhc)
{
	if (ZMQData.status == ZeroMQStatus::CLIENT)
	{
		flatbuffers::Offset<Net::HandController> hc = Net::CreateHandController(*builder, Net::e_HandController_rhc, &VECTOR3_To_Vec3(rhc));
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_HandController, hc.Union());
		builder->Finish(packet);

		if (debugVerbose)
			LogClient("SEND RHC");

		SendPacketExplicit();
		return true;
	}
	return false;
}

bool Multiplayer::SendThc(VECTOR3 thc)
{
	if (ZMQData.status == ZeroMQStatus::CLIENT)
	{
		flatbuffers::Offset<Net::HandController> hc = Net::CreateHandController(*builder, Net::e_HandController_thc, &VECTOR3_To_Vec3(thc));
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_HandController, hc.Union());
		builder->Finish(packet);

		if (debugVerbose)
			LogClient("SEND THC");

		SendPacketExplicit();
		return true;
	}
	return false;
}

bool Multiplayer::SendAca(VECTOR3 aca)
{
	if (ZMQData.status == ZeroMQStatus::CLIENT)
	{
		flatbuffers::Offset<Net::HandController> hc = Net::CreateHandController(*builder, Net::e_HandController_aca, &VECTOR3_To_Vec3(aca));
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_HandController, hc.Union());
		builder->Finish(packet);

		if (debugVerbose)
			LogClient("SEND ACA");

		SendPacketExplicit();
		return true;
	}
	return false;
}

bool Multiplayer::SendTtca(VECTOR3 ttca)
{
	if (ZMQData.status == ZeroMQStatus::CLIENT)
	{
		flatbuffers::Offset<Net::HandController> hc = Net::CreateHandController(*builder, Net::e_HandController_ttca, &VECTOR3_To_Vec3(ttca));
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_HandController, hc.Union());
		builder->Finish(packet);

		if (debugVerbose)
			LogClient("SEND TTCA");

		SendPacketExplicit();
		return true;
	}
	return false;
}

bool Multiplayer::SendThruster(const char* name, int index, double value)
{
	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		flatbuffers::Offset<flatbuffers::String> nam = builder->CreateString(name);

		flatbuffers::Offset<Net::Thruster> thruster = Net::CreateThruster(*builder, nam, index, value);
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_Thruster, thruster.Union());
		builder->Finish(packet);

		if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
			LogHost("SEND THRUSTER");
		
		SendPacketBroadcast();
		return true;
	}
	return false;
}

bool Multiplayer::SendRadar(double range, double rate, double light)
{
	if (!sendRadar)
	{
		radars.push_back({range, rate, light});
		return true;
	}
	
	sendRadar = false;

	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		flatbuffers::Offset<Net::Radar> radar = Net::CreateRadar(*builder, range, rate, light);
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_Radar, radar.Union());
		builder->Finish(packet);

		if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
			LogHost("SEND RADAR");

		SendPacketBroadcast();
		return true;
	}

	return false;
}

bool Multiplayer::SendCrossPointer(VECTOR3 left, VECTOR3 right)
{
	if (!sendCrossPointer)
	{
		crossPointers.push_back({ left, right });
		return true;
	}

	sendRadar = false;

	char buf[512];
	if (ZMQData.status == ZeroMQStatus::HOST)
	{
		flatbuffers::Offset<Net::XPointer> xPointer = Net::CreateXPointer(*builder, &VECTOR3_To_Vec3(left), &VECTOR3_To_Vec3(right));
		flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_XPointer, xPointer.Union());
		builder->Finish(packet);

		if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
			LogHost("SEND CROSS POINTER");

		SendPacketBroadcast();
		return true;
	}
	return false;
}

bool Multiplayer::SendTelemetry()
{
	for (size_t i = 0; i < telemSchedule.size(); i++)
	{
		TelemSchedule* tm = &telemSchedule.at(i);

		if (oapiGetSimTime() < tm->lastSent + tm->freq)
			continue;

		switch (tm->type)
		{
			case Net::e_Telemetry_ecs_cryo:
				// Get Radiator Flow Control Switch states to determine RAD VLV 1/2
				int radpwr = conn.GetState("EcsRadiatorsFlowContPwrSwitch");

				flatbuffers::Offset<Net::TelemCryo> cryo = Net::CreateTelemCryo(*builder,
					saturn->GetMissionTime(),
					saturn->MissionTimerDisplay.GetHours(),
					saturn->MissionTimerDisplay.GetMinutes(),
					saturn->MissionTimerDisplay.GetSeconds(),
					999.9,
					saturn->CabinPressSensor.GetValue(),
					saturn->SuitPressSensor.GetValue(),
					saturn->SuitCabinDeltaPressSensor.GetValue(),
					saturn->SuitCompressorDeltaPSensor.GetValue(),
					saturn->O2SurgeTankPressSensor.GetValue(),
					999.9,
					999.9,
					999.9,
					saturn->O2SupplyManifPressSensor.GetValue(),
					saturn->ECSO2FlowO2SupplyManifoldSensor.GetValue(),
					saturn->SuitTempSensor.GetValue(),
					saturn->CabinTempSensor.GetValue(),
					saturn->CO2PartPressSensor.GetValue(),
					saturn->WasteH2OQtySensor.GetValue(),
					999.9,
					saturn->PotH2OQtySensor.GetValue(),
					999.9,
					saturn->UrineDumpTempSensor.GetValue(),
					saturn->WasteH2ODumpTempSensor.GetValue(),
					saturn->GlycolAccumQtySensor.GetValue(),
					saturn->GlycolPumpOutPressSensor.GetValue(),
					saturn->PriRadInTempSensor.GetValue(),
					saturn->ECSRadOutTempSensor.GetValue(),
					saturn->PriEvapInletTempSensor.GetValue(),
					saturn->GlyEvapOutSteamTempSensor.GetValue(),
					999.9,
					saturn->GlyEvapOutTempSensor.GetValue(),
					radpwr == 2 ? 1.0 : 0.0,
					999.9,
					saturn->SecGlycolAccumQtySensor.GetValue(),
					saturn->SecGlyPumpOutPressSensor.GetValue(),
					saturn->SecRadInTempSensor.GetValue(),
					saturn->SecRadOutTempSensor.GetValue(),
					saturn->SecEvapOutSteamPressSensor.GetValue(),
					999.9,
					123.4,
					567.8,
					saturn->O2Tank1PressSensor.GetValue(),
					saturn->O2Tank1QuantitySensor.GetValue() * 100,
					saturn->O2Tank1TempSensor.GetValue(),
					0.0,
					saturn->O2Tank2PressSensor.GetValue(),
					saturn->O2Tank2QuantitySensor.GetValue() * 100,
					saturn->O2Tank2TempSensor.GetValue(),
					0.0,
					saturn->H2Tank1PressSensor.GetValue(),
					saturn->H2Tank1QuantitySensor.GetValue() * 100,
					saturn->H2Tank1TempSensor.GetValue(),
					0.0,
					saturn->H2Tank2PressSensor.GetValue(),
					saturn->H2Tank2QuantitySensor.GetValue() * 100,
					saturn->H2Tank2TempSensor.GetValue(),
					0.0
					);

				flatbuffers::Offset<Net::NetPacket> packet = Net::CreateNetPacket(*builder, Net::NetData_TelemCryo, cryo.Union());
				builder->Finish(packet);

				if (ZMQData.status == ZeroMQStatus::HOST && debugVerbose)
					LogHost("SEND TELEM:CSM CRYO");

				SendPacketBroadcast();
				tm->lastSent = oapiGetSimTime();
				break;
		}
	}
	
	return false;
}
