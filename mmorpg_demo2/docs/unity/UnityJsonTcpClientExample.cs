using System;
using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using UnityEngine;

public class UnityJsonTcpClientExample : MonoBehaviour
{
    [Serializable]
    public class LoginRequest
    {
        public string cmd = "login";
        public string name;
    }

    [Serializable]
    public class ListPlayersRequest
    {
        public string cmd = "list_players";
        public int offset;
        public int limit = 10;
    }

    [Serializable]
    public class FriendAddRequest
    {
        public string cmd = "friend_add";
        public string target;
    }

    [Serializable]
    public class FriendListRequest
    {
        public string cmd = "friend_list";
    }

    [Serializable]
    public class SayRequest
    {
        public string cmd = "say";
        public string target;
        public string message;
    }

    [Serializable]
    public class QuitRequest
    {
        public string cmd = "quit";
    }

    [Serializable]
    public class PlayerInfo
    {
        public string name;
        public int level;
    }

    [Serializable]
    public class ServerEnvelope
    {
        public string type;
        public bool ok;
        public string message;
        public string name;
        public int level;
        public int exp;
        public string game;
        public string target;
        public string from;
        public int offset;
        public PlayerInfo[] players;
        public string[] friends;
    }

    public string host = "127.0.0.1";
    public int port = 5001;

    private TcpClient client;
    private StreamReader reader;
    private StreamWriter writer;
    private CancellationTokenSource cts;

    public async Task ConnectAsync()
    {
        cts = new CancellationTokenSource();
        client = new TcpClient();
        await client.ConnectAsync(host, port);

        NetworkStream stream = client.GetStream();
        reader = new StreamReader(stream, Encoding.UTF8);
        writer = new StreamWriter(stream, new UTF8Encoding(false)) { AutoFlush = true };

        _ = ReceiveLoopAsync(cts.Token);
    }

    public Task LoginAsync(string playerName)
    {
        return SendJsonAsync(new LoginRequest { name = playerName });
    }

    public Task ListPlayersAsync(int offset = 0, int limit = 10)
    {
        return SendJsonAsync(new ListPlayersRequest { offset = offset, limit = limit });
    }

    public Task AddFriendAsync(string target)
    {
        return SendJsonAsync(new FriendAddRequest { target = target });
    }

    public Task FriendListAsync()
    {
        return SendJsonAsync(new FriendListRequest());
    }

    public Task SayAsync(string target, string message)
    {
        return SendJsonAsync(new SayRequest { target = target, message = message });
    }

    public async Task DisconnectAsync()
    {
        if (writer != null)
        {
            await SendJsonAsync(new QuitRequest());
        }

        cts?.Cancel();
        writer?.Dispose();
        reader?.Dispose();
        client?.Close();
    }

    private async Task SendJsonAsync<T>(T request)
    {
        string json = JsonUtility.ToJson(request);
        Debug.Log("TX " + json);
        await writer.WriteLineAsync(json);
    }

    private async Task ReceiveLoopAsync(CancellationToken token)
    {
        while (!token.IsCancellationRequested && client != null && client.Connected)
        {
            string line = await reader.ReadLineAsync();
            if (line == null)
            {
                break;
            }

            Debug.Log("RX " + line);

            if (!line.StartsWith("{"))
            {
                continue;
            }

            ServerEnvelope envelope = JsonUtility.FromJson<ServerEnvelope>(line);
            if (envelope == null)
            {
                continue;
            }

            switch (envelope.type)
            {
                case "login":
                    Debug.Log($"Login ok: {envelope.name} lv={envelope.level} game={envelope.game}");
                    break;
                case "player_list":
                    Debug.Log($"Player list count: {(envelope.players == null ? 0 : envelope.players.Length)}");
                    break;
                case "friend_added":
                    Debug.Log("Friend added: " + envelope.target);
                    break;
                case "friend_list":
                    Debug.Log($"Friend count: {(envelope.friends == null ? 0 : envelope.friends.Length)}");
                    break;
                case "chat":
                    Debug.Log($"Chat from {envelope.from}: {envelope.message}");
                    break;
                case "error":
                    Debug.LogWarning("Server error: " + envelope.message);
                    break;
            }
        }
    }

    private async void OnDestroy()
    {
        await DisconnectAsync();
    }
}
