
#include "Plugin.hpp"



CREATE_PLUGIN(g_pStreamlinePlugin, StreamlinePlugin);

StreamlinePlugin::StreamlinePlugin()
{
	_streamline = new Streamline;
}

/// <summary>
/// Called after the plugin is loaded
/// </summary>
/// <returns></returns>
//bool StreamlinePlugin::Create()
//{
//	
//
//	return true;
//}

/// <summary>
/// Called just before the plugin is unloaded
/// </summary>
void StreamlinePlugin::Destroy()
{
	// Nothing else calls Streamline::Destroy, so slShutdown never ran: the
	// sl.interposer worker thread kept running after this DLL was freed and
	// called LogCallback in the unloaded module (release game crashed on quit).
	// Plugins unload in reverse load order, so the D3D device is still alive.
	if (_streamline != nullptr)
		_streamline->Destroy();
	SAFE_DELETE(_streamline);
}

/// <summary>
/// Called by the engine to retrieve version info about this plugin
/// </summary>
/// <param name="data">A pointer to the VersionInfo instance representing this plugin</param>
void StreamlinePlugin::GetVersionData(VersionData* data)
{
	data->author = "HexPerson";
	data->description = "NVIDIA Streamline integration (DLSS / NRD)";
	data->majorVersion = 1;
	data->minorVersion = 0;
	data->name = "Streamline Plugin";
}

/// <summary>
/// Factory function used by the engine to retrieve implemented interfaces
/// </summary>
/// <param name="interfaceName">The name of the interface being searched for</param>
/// <returns>A pointer to an implemented interface if found, or null if not.</returns>
HexEngine::IPluginInterface* StreamlinePlugin::CreateInterface(const std::string& interfaceName)
{
	// generally you'd use a InterfaceName from the interface you want to override, e.g. IModelImporter::InterfaceName as this is guaranteed to be correct for the version being implemented.
	// You can use string literals too, but its not recommended
	//
	if (interfaceName == HexEngine::IStreamlineProvider::InterfaceName)
		return _streamline;

	return nullptr;
}
