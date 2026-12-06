//
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
// Author:  David Elder
//

#include "Stdafx.h"

#include "AsyncComputeApp.h"

#include "Graphics\CommandContext.h"
#include "Graphics\CommonStates.h"

using namespace Luna;
using namespace Math;
using namespace std;


AsyncComputeApp::AsyncComputeApp(uint32_t width, uint32_t height)
	: Application{ width, height, s_appName }
{
}


int AsyncComputeApp::ProcessCommandLine(int argc, char* argv[])
{
	// Handle commandline arguments here
	return Application::ProcessCommandLine(argc, argv);
}


void AsyncComputeApp::Configure()
{
	// Application config, before device creation
	Application::Configure();
}


void AsyncComputeApp::Startup()
{
	// Application initialization, after device creation
}


void AsyncComputeApp::Shutdown()
{
	// Application cleanup on shutdown
}


void AsyncComputeApp::Update()
{
	// Application update tick
	// Set m_bIsRunning to false if your application wants to exit
}


void AsyncComputeApp::Render()
{
	// Application main render loop
	Application::Render();
}


void AsyncComputeApp::CreateDeviceDependentResources()
{
	// Create any resources that depend on the device, but not the window size
}


void AsyncComputeApp::CreateWindowSizeDependentResources()
{
	// Create any resources that depend on window size.  May be called when the window size changes.
}