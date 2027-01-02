'use strict';
const fs = require('fs');
const path = require('path');
const vscode = require('vscode');
const { LanguageClient } = require('vscode-languageclient/node');

let client;

exports.activate = async context => {
	const settings = vscode.workspace.getConfiguration('hsl');
	const bundled = path.join(context.extensionPath, 'bin', process.platform === 'win32' ? 'hsl-lsp.exe' : 'hsl-lsp');
	const command = settings.get('serverPath') || (fs.existsSync(bundled) ? bundled : 'hsl-lsp');
	client = new LanguageClient('hsl', 'HSL', { command }, {
		documentSelector: [{ language: 'hsl' }],
		initializationOptions: JSON.parse(JSON.stringify(settings)),
		synchronize: { configurationSection: 'hsl' },
	});
	await client.start();
};
exports.deactivate = () => client && client.stop();
